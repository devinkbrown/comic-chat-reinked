# ArmorTLS for Comic Chat

The adapter exposes the TLS 1.3 client from [ArmorTLS v0.2.0 (`63de4a8`)](https://github.com/devinkbrown/ArmorTLS/commit/63de4a8), synced from Onyx Server `0.13.0+8e945617ce8a`, through the C interface in `armor_tls.h`. The `onyx` directory contains the transitive source closure referenced by that client, plus three Comic Chat-only Onyx modules (`ogc_device_directory.zig`, `cadencevis_delta.zig`, `cadencevox_adpcm.zig`), and the upstream license and notice (`onyx/LICENSE`, `onyx/NOTICE.md`). Upgrades in v0.2.0 include constant-time P-384 ECDH, hybrid `SecP256r1MLKEM768` (`0x11EB`) and `SecP384r1MLKEM1024` (`0x11ED`), standalone ML-KEM-512/768/1024 (`0x0200..0x0202`), ML-DSA-44/65/87 TLS 1.3 verification & RFC 9881 §6 signing, RFC 10073 composite ML-DSA, PQ HPKE (`X-Wing`, `ML-KEM-768`, `SHAKE256`) and ECH discovery, CT v2, strict ALPN, validated path metadata, and Onyx Server `8e945617` security hardening. Comic Chat's minimal patch to `tls_client.zig` records `peer_leaf_sha256` and omits IP literals / strips trailing dots from ClientHello SNI per RFC 6066 §3. The runtime uses the caller's existing network connection.

## Build

Install Zig 0.17.0 and Python 3. Run the command for the target platform from the repository root. The Windows build also emits an import library beside the DLL.

```sh
python armortls/build.py --zig zig --output build/comic_chat_armor.dll
python3 armortls/build.py --zig zig --output build/libcomic_chat_armor.so
```

For cross-compilation, pass a Zig target such as `--target x86_64-linux-musl` or `--target x86_64-freebsd`. Deploy the shared library for the same architecture and operating system as the application.

## Trust and I/O

Supply the expected hostname or IP address, trusted DER-encoded root certificates and the current Unix time. When using the Windows system root store, enable the additional Windows chain policy in `cc_armor_create`. A private application CA bundle defines an explicit trust store of its own.

### Client certificates

Before `cc_armor_start`, `cc_armor_set_client_identity` loads one PEM certificate and its unencrypted private key. Supported keys are PKCS#8 Ed25519, ECDSA P-256 and RSA, SEC1 P-256 (`EC PRIVATE KEY`) and PKCS#1 RSA (`RSA PRIVATE KEY`). The key must match the certificate. Encrypted keys are refused. The certificate is sent only when the server asks for one. The call also returns the certificate's SHA-256, the CertFP that IRC services register. The adapter wipes its copy of the key when the client is destroyed.

### Unverified servers

`cc_armor_allow_unverified`, also called before `cc_armor_start`, accepts any server certificate: self-signed, expired, for another name or from an unknown CA. The handshake still proves that the server holds the key for the certificate it presents. Nothing proves who that server is. After the server's certificate arrives, `cc_armor_peer_fingerprint` returns the SHA-256 of its leaf certificate, so a user can compare it with the fingerprint published by the operator. To pin a server that uses its own certificate, combine the two: allow unverified certificates, then compare the fingerprint when the handshake reports readiness and close the connection on a mismatch before sending any data. The engine still verifies the server's handshake signature with the presented certificate's key, so a match proves the server holds that certificate's private key. Both Comic Chat clients treat a pinned match as verified TLS. Both Comic Chat clients treat such a connection as unverified. On it they disable passwords, session tokens and every Onyx trust feature.

Copy outgoing ciphertext and incoming plaintext before the next call on the same client. Send outgoing bytes in order, including handshake messages, post-handshake key updates and the close notification. Begin IRC registration after the authenticated handshake reports readiness. Stop using a failed client. An authenticated peer close sets `peer_closed`. A bare transport EOF has no such assurance.

Both Comic Chat clients use ArmorTLS for every TLS connection; neither links OpenSSL. To check that ArmorTLS interoperates with an independent implementation, the adapter test talks to a TLS server written with Python's standard `ssl` module, which is used only as the remote peer. Provide a test chain with the `localhost` DNS SAN, its matching unencrypted key and the issuing CA certificate. For a certificate with loopback IP SANs, add `--ip-san 127.0.0.1 --ip-san ::1` to verify both identities and inspect the ClientHello SNI received by the server. The negative tests use the documentation addresses `192.0.2.1` and `2001:db8::1`.

```sh
python3 armortls/test_adapter.py build/libcomic_chat_armor.so localhost.crt localhost.key ca.crt
```

To test client certificates, add `--client-ca` with the CA that issued them and one `--client-identity` per PEM file. The server then requires a client certificate and checks each fingerprint. `--reject PEM ERROR` checks that a bad identity, such as an encrypted key or a key for another certificate, fails with the named error. The same run connects with unverified mode to a wrong host name, an untrusted CA and a far-future clock, and checks the reported server fingerprint.

## Onyx group cryptography

The group adapter in `ogc.zig` exposes ODD1 device validation, Ed25519 signatures, AES-256-GCM room envelopes and P-256/HKDF target-specific welcomes in `ogc.h`. The ODD1 codec in `onyx/src/crypto/ogc_device_directory.zig` is the upstream server's [device directory module](https://github.com/devinkbrown/onyx-server/blob/9ce547ed1acb21ea820f71a07171020b3342fd81/src/proto/e2ee_device_directory.zig). The group implementation follows the [pinned first-party client](https://github.com/devinkbrown/onyx/tree/d32dae705b199326cfe43a2b9664bd075488d577/src/lib/e2ee). An OS-vault-only random root derives separate signing and wrapping keys scoped to the verified server endpoint and account.

## Native media codecs

The desktop call engine uses `cadence.zig` to call the original [CadenceVox ADPCM](https://github.com/devinkbrown/onyx-server/blob/9ce547ed1acb21ea820f71a07171020b3342fd81/src/substrate/cadencevox_adpcm.zig) and [CadenceVis RLE](https://github.com/devinkbrown/onyx-server/blob/9ce547ed1acb21ea820f71a07171020b3342fd81/src/substrate/cadencevis_delta.zig) implementations. Both files retain their upstream licensing notices.

## Encrypted media handshake fixture

`media_handshake.zig` verifies a received Onyx signed-v2 handshake for one printable ASCII `#channel` of up to 128 bytes. The caller supplies the active room and an independently verified pair of peer keys. The verifier requires canonical padded base64, version 2, a nonzero 16-byte attachment ID, two valid uncompressed P-256 points and a strict Ed25519 signature over the room and all unsigned fields. It returns the attachment, ephemeral public key and call nonce. The primitive has no call state. A replay of a genuine handshake can verify again. Applications must bind its result to a current verified account, device, room, attachment and call generation.

The fixture runs separately from the Qt call dialog. Three native test groups compare the exact pinned browser sender bytes, exercise independent key substitution and compare alternative encodings. The live test starts a disposable daemon, signs in two accounts over verified WSS, checks refusal before enrollment and after a signature change, and checks the enrolled sender's envelope byte-for-byte at the other subscriber.

```sh
zig test armortls/media_handshake.zig -O ReleaseSafe
node armortls/tests/media_handshake_oracle.mjs /path/to/onyx-client
python clients/portable/tests/live_onyx_media_handshake.py --daemon /path/to/onyx-server --client-source /path/to/onyx-client --cert localhost.crt --key localhost.key --ca ca.crt
```

The tests use the repository's Zig 0.17 toolchain, Node 24+ with WebCrypto, Git and Python. The oracle reads the first-party sender at `d32dae705b199326cfe43a2b9664bd075488d577`. The real server check used `9ce547ed1acb21ea820f71a07171020b3342fd81`.

### Directional session and group-key wrapping

`media_pairwise.zig` derives separate send and receive keys using ephemeral P-256 ECDH and HKDF-SHA256. Both call nonces, both ephemeral public keys and the room enter the derivation. A group-key wrap is exactly 60 bytes comprising a 12-byte IV, a 32-byte encrypted group key and a 16-byte AES-GCM tag. The IV uses an OS-random eight-byte session prefix and a big-endian 32-bit counter. The wrap authenticates the room, both nick/attachment tuples and the epoch. The native receiver also checks both attachment IDs byte-for-byte because the pinned client's AAD lowercases the base64url tokens.

The native primitive accepts printable ASCII `#channels` and ASCII IRC nicknames. The ASCII scope avoids mismatching JavaScript Unicode lowercasing. Each single-owner session binds two physical attachments. Opens accept increasing epochs and counters for one authenticated remote IV prefix, and require an independently supplied call-wide epoch floor. Invalid input leaves the session's receive state intact. Destroy the session when its call, account, device, attachment or membership grant ends. The call owner must verify the current leader and reject stale events before passing a route to this primitive. Pairwise ratcheting, multi-party leader election and media-frame encryption remain outside this implementation.

```sh
zig test armortls/media_pairwise.zig -O ReleaseSafe
node armortls/tests/media_pairwise_oracle.mjs /path/to/onyx-client
zig build-exe armortls/media_pairwise_test_peer.zig -O ReleaseSafe -femit-bin=wrap-peer
python clients/portable/tests/live_onyx_media_handshake.py --daemon /path/to/onyx-server --client-source /path/to/onyx-client --cert localhost.crt --key localhost.key --ca ca.crt --wrap-peer ./wrap-peer
```

The oracle executes the pinned client's `MooringSession`, `MooringGroup`, replay guard and transcript helpers under Node WebCrypto. The native test checks four directional key values and two independently generated wrapped keys. The live fixture exercises both implementations on a real WSS relay with enrolled, signed handshakes. At epoch 8 the first-party importer opens the native wrap and uses the recovered key for an encrypted test challenge. At epoch 9 the native importer opens the first-party wrap and checks the full group key. Both use public fixture identities. These tests exchange keys without capturing or delivering audio or video. [First-party pairwise session](https://github.com/devinkbrown/onyx/blob/d32dae705b199326cfe43a2b9664bd075488d577/src/lib/cadence-media/MooringSession.ts) and [group wrapping](https://github.com/devinkbrown/onyx/blob/d32dae705b199326cfe43a2b9664bd075488d577/src/lib/cadence-media/MooringGroup.ts)

### Signed media frames

`media_frame.zig` implements the encrypted inner payload for CadenceVox audio (band 66) and CadenceVis delta/keyframe video (band 67). One epoch owner shares a single 8-byte random IV prefix and increasing 32-bit big-endian counter across outgoing media kinds. The frame contains the sender's 16-byte attachment, the 12-byte IV, AES-256-GCM ciphertext and tag, and an Ed25519 signature. The signature binds the epoch, attachment, room, sender, audio/video kind, keyframe flag and entire authenticated ciphertext. The outer Cadence sequence and timestamp remain transport metadata.

The receiver checks the expected stream ID, band, codec, keyframe flag and independently admitted device before authenticating the frame. It verifies the signature before allocating plaintext. Successful GCM authentication commits the IV to a 1,024-counter sliding window. A known attachment keeps one IV prefix per epoch, and at the 256-prefix limit new attachments are refused until rekey. Keeping existing windows prevents replay after eviction. ASCII room and nickname limits match the pairwise primitive. The maximum accepted plaintext allows the 23-byte Cadence header, 16-byte transport MAC and 108-byte inner overhead to fit inside the daemon's 4 MiB WebSocket payload limit. [First-party frame sender and receiver](https://github.com/devinkbrown/onyx/blob/d32dae705b199326cfe43a2b9664bd075488d577/src/lib/cadence-media/MediaEngine.ts) and [WebSocket bound](https://github.com/devinkbrown/onyx-server/blob/9ce547ed1acb21ea820f71a07171020b3342fd81/src/daemon/helix/ws_snapshot.zig)

```sh
zig test armortls/media_frame.zig -O ReleaseSafe
zig build-exe armortls/media_frame_test_peer.zig -O ReleaseSafe -femit-bin=frame-peer
node armortls/tests/media_frame_oracle.mjs /path/to/onyx-client --native ./frame-peer
```

The test compares exact first-party signed payloads for all three frame types. It also passes fresh native frames through the pinned client's datagram receiver and first-party frames through native strict signature verification and decryption. The tests use synthetic codec input and local callbacks. The call owner still needs to maintain a verified live roster and epoch, retire outstanding work on identity or membership changes, and deliver authorized WebSocket media to real codecs. A revoked owner must be destroyed. Reconstructing a receiver with an old key and epoch discards its replay history.

### Two-attachment call ownership

`media_owner.zig` is the supported source-only lifecycle boundary. It holds up to eight independent calls in one process, with one active call per local device signing key and one admitted remote attachment per call. A ticket contains a random call ID, a generation number and a fresh random generation nonce. Copies address the same state. Starting a call generates a new local attachment, ephemeral P-256 key pair and call nonce. The handshake, pairwise derivation, frames and owner use the same printable-ASCII room validator in `media_route.zig`.

The host must verify the connection, account, room membership, media kind, sender device and exact current physical attachment. `admit` checks that attachment against the signed handshake. The two peers elect their leader by the first-party nick/attachment ordering. The leader generates every group key locally. The recipient can install a key only from a correctly addressed, authenticated wrap at a higher epoch. Admission, epoch installation and teardown invalidate earlier tickets and wipe queued output. `revokeCall` works with the stable call ID even when a concurrent rotation changed the generation. Restart with a new owner after any loss of authoritative state.

The host must explicitly provision one private local storage directory per device. The key log and checkpoint are bound to both local public keys. Their contents are fingerprints and count/chain receipts. An exclusive file lock serializes updates across processes. Installation requires both the newly appended record and its updated checkpoint to be flushed. A missing file, mismatched device, truncated record, one-file rollback, previously used key or a full 4,096-entry log prevents installation. An authenticated replacement that fails storage validation retires the call. A torn update may require recovery using the complete trusted history. Reprovisioning a previously used identity, or restoring a coherent older copy of **both** files, can erase evidence of prior use. Protection against whole-store rollback requires an independently trusted monotonic anchor. The implementation never prunes receipts or reprovisions automatically.

The owner holds signed offers, wrapped keys, encrypted frames and verified playback in a queue limited to eight entries and 8 MiB per call. Only a small, single-use receipt travels through deferred host queues. The receipt includes the origin ticket, a monotonic sequence, byte count and a per-call keyed tag. A full queue reports `QueueFull` before a send counter or receive replay entry is consumed. The host can drop a receipt to release capacity.

At the verified network or playback destination, the host supplies its **current** ticket and a destination buffer to `takeNetwork` or `takePlayback`. A successful take copies its bytes and routing metadata, wipes the owner's buffer, and consumes the receipt. A contended take or drop immediately returns `Busy`. A short buffer, wrong destination, changed generation, altered receipt or mismatched output type leaves the destination untouched. Final takes run bounded memory operations under the gate. They invoke no host callback, allocator or disk operation. A parked host consumer holds only a receipt and cannot hold up revocation.

A successful take transfers ownership to the host. The destination should supply preallocated writable memory and wipe it after use. A try-lock bounds lock acquisition. Copying and wiping up to one maximum-size frame still takes time and can incur OS paging. Later transport or codec queues, buffers already copied to a device, and scheduled playback require their own endpoint cancellation and lifetime controls. Core revocation wipes pending data and cannot retract a completed handoff. One linked owner instance serializes producers, cryptography and disk operations across calls. Storage latency can still delay lifecycle changes. Separate library instances have separate registries. Zig offers no hostile-code isolation. Importing an internal opaque core directly bypasses the supported lifecycle. This source slice has no C ABI, real codec/scheduler integration or public encrypted-call control.

```sh
zig test armortls/media_owner.zig -O ReleaseSafe
zig build-exe armortls/media_owner_restart_test.zig -O ReleaseSafe -femit-bin=owner-restart
python armortls/tests/media_owner_restart.py ./owner-restart
```

The restart fixture runs three processes against the same private test directory. Each creates fresh local handshake material. A genuine leader wrap of a previously accepted key fails after process restart, and a new key succeeds. The threaded fixture parks a consumer with queued playback and outbound receipts, revokes its call on another thread, starts a replacement, and verifies that both old receipts fail without touching the destination. Additional tests exercise contention, typing, duplicate receipts, queue limits, and retry without consuming a nonce or replay entry.

### Encrypted binary media on WSS

The two-attachment source-only owner can bind a call to `onyx.irc-media.v1` on a verified TLS WebSocket. The host supplies a unique physical connection ID, the authenticated IRC server name, the remote nick and each participant's confirmed audio/video grants to `beginWs`. Treat screen capture as video only when the authorized source is the screen. `acceptWsMacKey` accepts the direct, untagged server `EVENT <self> MEDIA MACKEY <room> <base64>` on that connection. A valid replacement with different key material or an addressed, malformed key retires the call and discards queued output. Treat the input line and decoded sender key as credentials.

`queueWsSealed` builds a 23-byte little-endian Cadence header, the signed and encrypted inner record, and a 16-byte HMAC-SHA256 tag over the header and complete record. Audio uses band 66 and codec 1. Video delta and keyframes share band 67 and codec 2. The outer sequence advances independently for audio and video. The stream ID binds the folded room, nick and media kind. The complete packet is bounded to 4 MiB. `takeWsNetwork` requires the same physical connection and current generation. The strict parser requires the tag and exact declared payload length, accepts only supported flags and checks the timestamp is representable by the pinned browser.

The server issues each participant its **own** sender MAC key. It verifies that sender's HMAC, current membership, kind grant, stream and attachment, then forwards the packet byte for byte. On receipt, `queueWsPlayback` requires that the host delivered the packet on the bound authenticated WSS connection. It checks the admitted peer's media grant, stream, physical attachment, signature, GCM tag, epoch and inner nonce replay window. A recipient lacks its peer's relay MAC key. It relies on TLS plus the relay for the outer header and tag and on the signed inner record for end-to-end authenticity. Outer sequence and timestamp never drive authorization, replay or playback scheduling in this implementation.

```sh
zig test armortls/media_owner.zig -O ReleaseSafe
zig build-exe armortls/media_ws_test_peer.zig -O ReleaseSafe -femit-bin=ws-peer
node armortls/tests/media_ws_oracle.mjs /path/to/pinned-client ./ws-peer
python clients/portable/tests/live_onyx_media_handshake.py --daemon /path/to/pinned-daemon --client-source /path/to/pinned-client --cert localhost.crt --key localhost.key --ca ca.crt --ws-peer ./ws-peer
```

The browser's encoder and HMAC implementation produce identical signed audio, video delta and video keyframe datagrams. A disposable WSS daemon running with mandatory MACs relays synthetic signed audio between two SASL accounts with enrolled attachments. The native receiver accepts the first delivery and rejects the retransmission on the same epoch. The live test also exercises outer MAC, stream, attachment and media-kind refusals. It uses fixture device identities and an injected group key. A separate fixture exercises the real handshake and key-wrap commands.

The public call dialog still needs authenticated capability and membership updates, binding of capture source and grants, live epoch distribution, screen/camera/microphone capture, playout and cancellation at the actual socket or codec. Leaving, reconnecting or changing grants requires the host to revoke the owner, clear captured work and retire external playback. Whole-store rollback of the two key-history files still requires an independent monotonic anchor. [Pinned client encoder](https://github.com/devinkbrown/onyx/blob/d32dae705b199326cfe43a2b9664bd075488d577/src/lib/cadence-media/cadenceFrame.ts) and [pinned server relay](https://github.com/devinkbrown/onyx-server/blob/9ce547ed1acb21ea820f71a07171020b3342fd81/src/daemon/server/media_signaling_cmd.zig)

### Live two-owner acceptance fixture

Two persistent native processes use the WSS-bound owner with separate device histories and preverified fixture identity keys. The host negotiates verified TLS, SASL and the binary media subprotocol, enrolls both accounts, confirms each peer's account using the daemon's WHOIS 330, and requests one complete two-person `MEDIA ROSTER` on each connection. The direct server response must match the recipient and room, contain both expected nicks exactly once, and end with `count=2`. This profile supports unmuted voice and camera grants. Unexpected members, duplicate rows, incomplete replies and unsupported grants prevent startup. The host watches membership while the query is in flight.

Each owner generates its own attachment, nonce and ephemeral P-256 key. The host conveys each fresh attachment to the other process through a separate local confirmation channel. The receiver compares this independently supplied value and both trusted device keys to the signed server-delivered handshake. The first observed peer offer is pinned while confirmation is pending. The owner parses exact group-key source, destination, attachment, epoch and ciphertext fields under the physical connection and current ticket. A changed offer or an authoritative membership, attachment or grant change retires the call. Duplicate offers for its existing physical participants are harmless. Explicit local departure revokes the owner before sending `MEDIA LEAVE`.

```sh
zig build-exe armortls/media_live_owner_test_peer.zig -O ReleaseSafe -femit-bin=live-owner-peer
python clients/portable/tests/live_onyx_media_handshake.py --daemon /path/to/pinned-daemon --client-source /path/to/pinned-client --cert localhost.crt --key localhost.key --ca ca.crt --owner-peer ./live-owner-peer
```

The live daemon carried the two checked owners' handshakes and two independently generated epoch keys in authenticated wraps. Both directions encoded and decoded synthetic 20 ms mono audio frames with CadenceVox and 80×60 RGB332 keyframes with CadenceVis. The receiver compared all 960 decoded audio samples with a local codec reference and all 4,800 pixels with the prescribed source pattern. Replaying a frame or delivering a previous epoch's frame failed. After actual media departure, the remaining participant's queued playback and socket send both failed, and the daemon reported one remaining member. The fixture has deterministic long-term **test** identities, independent confirmation over local pipes, and synthetic payloads. Public identity selection, attachment confirmation, race-free application event dispatch for every account/permission change, more than two physical participants, real codec capture/playout, timing, and cancellation after handing bytes to an external device or socket remain unfinished. Coordinated rollback of the full device key-history store still needs an independent monotonic anchor.

### Authenticated media authority in the source fixture

`beginAuthenticatedWs` starts a held owner on a dedicated SASL-authenticated TLS socket that negotiated `onyx.irc-media.v1`. It needs the expected local and remote accounts, independently trusted device key pairs, and the expected IRCX room encryption policy. A single dispatcher must report every inbound authority line in order with its original socket identifier and consecutive sequence number, before dispatching dependent data. The host must revoke the owner on connection, local account, device, policy or permission loss and on suspend. No earlier request may remain outstanding on the socket.

Nine sequential queries check the active SASL and account-notify capabilities, computed room security, both nick-to-account WHOIS bindings, a single account identity enrollment and device advertisement for each account, and the complete two-person media roster. A policy match gates admission regardless of which supported policy value the host selected. Media packets always use the signed encrypted bands. The daemon's `IDENTITY KEY` carries an Ed25519 signature binding account, label and public signer. Its ODD1 advertisement is a public record delivered over verified TLS; the owner validates its canonical bytes and derived identifier against the independent device pin. The subsequently verified physical attachment handshake signs both long-term device keys and the room. This fixture supports one trusted device per account, two confirmed physical attachments and unmuted voice/camera grants.

A reply from another socket cannot act on the owner. Tagged or batched positive proofs, out-of-order rows or callbacks, duplicate or incomplete listings, account changes, capability loss, policy or mode changes, and scoped membership or grant changes prevent further handoffs. Tagged losses still retire the call. An incoming targeted group-key event clears queued output and holds publication until the exact pending wrap verifies. The host must close and bootstrap a fresh owner after authority loss. The source-only interface does not support renewing a lease from a cached directory.

The pinned daemon reports device-list mutations directly to the caller. It does not push every remote device retirement to each active peer. Every handoff checks a 30-second monotonic lifetime starting at the first bootstrap, and the host schedules `expireAuthority` to wipe idle state. A previously confirmed remote device may remain eligible for the remainder of that lifetime following a silent directory mutation. A prompt external invalidation or a protocol with push-backed directory revisions is still needed for immediate remote withdrawal. After a completed memory handoff, cancellation remains the destination's responsibility.

The live fixture accepts `--owner-ending leave`, `mute`, `cap`, `policy`, or `device` with `--owner-peer`. These run the real native owners and signed account/device query paths. The device case exercises the remote lease timer. The room-property writer receives numeric 818 outside the completed policy query. The adapter rejects that unsolicited reply and retires pending output. No Qt or released call controls use this adapter.
 
### Source-only media C ABI v1

`media_abi.h` and `media_abi.zig` expose the authenticated two-attachment owner to C11 and C++17. The standalone library exports only the checked WSS path. Each library instance owns a separate process-local registry. Link one instance, keep it loaded until calls and worker threads have stopped, and give each device its own private, already-created history directory. Explicit provisioning is for a new device. Reprovisioning a used identity or restoring a coherent older history and checkpoint retains the earlier rollback limitation.

1. Set `version` to `CCM_ABI_V1`, `struct_size` to `sizeof(ccm_config)`, and `reserved` to zero. Supply the expected accounts, independently trusted device keys, room policy, verified server and physical connection ID. Strings have explicit byte lengths. The history directory uses an absolute UTF-8 path.
2. Retain the lifetime token for authority updates, the 30-second expiry timer and destruction. Capture the separate generation token when scheduling media work. Successful admission, rotation and wrap acceptance return the new generation; earlier media work keeps its original token. The C++ `ccm_owner` owns destruction and updates its generation through `admit`, `rotate` and `accept_wrap`. Copying a C token provides another reference to the same state. C cannot enforce unique ownership.
3. On the verified socket's ordered dispatcher, call `ccm_requested` to start each query. Feed every authority event, with its original consecutive ordinal, to `ccm_event` before dependent work. Supply the independently confirmed attachment to `ccm_admit` and the original targeted wrap to `ccm_accept_wrap`. An authority-line failure can retire the entire call. Supplying an invalid or oversized authority-line range also retires the matching live call. Ordinary malformed operation arguments are rejected before media publication.
4. Queue offers, wraps, outbound codec frames or inbound datagrams and carry only their single-use receipts through deferred work. At the final destination use the current generation and the matching typed take. `ccm_delivery` returns owned-by-value route metadata and the exact output size. Use `ccm_receipt_size` for a bounded allocation hint up to `CCM_MAX_DATAGRAM`. The final take authenticates the receipt and checks its generation. `Busy` and `BufferTooSmall` leave the receipt available. Wrong destinations, old generations and replay cannot produce output. Already handed-off bytes remain the host's responsibility.
5. Call `ccm_destroy` on connection, account, policy, device or permission loss. It revokes the stable lifetime across generation changes; an old or previously destroyed lifetime returns `StaleGeneration`. `ccm_expire` returns `NotExpired` when called early. Capture the original lifetime/connection in timers.

Functions return NULL on success or an immutable NUL-terminated error name. Error strings belong to the loaded library. The interface has no callbacks, thread-local error buffer, raw owner pointers or secret-key export. The signing seed is a borrowed 32-byte host buffer for each signing operation. The adapter wipes its derived key pair after use. The host must protect and erase its own key and plaintext buffers, supply valid aligned storage throughout each call, keep input/output regions disjoint, and synchronize writes to shared caller data. Invalid native pointers cannot be made safe by a C ABI. Serialization guarantees cover the library's private state.

```sh
python armortls/tests/run_media_abi.py --zig /path/to/zig
```

The C fixture exercises two authenticated device directories, two fresh epochs, all three frame types, correct route metadata, short buffers, fabricated and copied receipts, simultaneous producers/consumers, teardown and stale callbacks. The C++ fixture checks move-only ownership, destructor behavior and independent replacement calls. Both compiled callers passed against the Windows x64 DLL and against the Linux x86-64 musl static archive running in a QEMU guest. The real daemon integration remains a separate native fixture. Public encrypted calling, remote retirements during the 30-second lease, whole-store rollback protection, and cancellation at the physical device/socket remain release gates.
 
### Qt call integration

The Qt call dialog currently carries authenticated, unencrypted native UDP audio and video. Encrypted interoperability with browser calls requires these additional pieces.

- Negotiate `onyx.irc-media.v1` over verified WSS, complete SASL, enable IRCX, subscribe to MEDIA events, join the channel and media kind, enroll the account's Ed25519 key with `IDENTITY ADD`, and receive the caller-specific `MACKEY`. On the tested daemon, `[media] enabled = true` and `ws_media_relay = true` are both necessary. With only the relay enabled, the default configuration returns numeric 421 for MEDIA. The fixture also requires transport MACs.
- Verify the server event's source and recipient and bind the sender to a trusted device in the live session. Supply fresh local ephemeral P-256 material, call nonce and attachment, complete directional ECDH/HKDF pairwise sessions, elect the lexicographically first authenticated nick/attachment tuple as leader, and open only group-key wraps targeting the local tuple. The server accepts canonical unsigned 64-bit decimal epochs. The pinned client accepts 1 through 4294967295.
- Carry the CadenceVox or CadenceVis payload in the encrypted WebSocket band with its nonce, AES-256-GCM tag, sender attachment and Ed25519 frame signature. Bind the signature to the current epoch, attachment, room, sender, media kind, keyframe bit and ciphertext. Derive the correct stream ID and transport HMAC from the applicable routing fields and `MACKEY`. Enforce replay windows before rendering. A publisher needs membership for the matching, unmuted media kind.
- Invalidate queued frames, pairwise sessions and group keys across call generation, channel, account, attachment and membership changes. Repeat the handshake when adding a media kind. Two-way encrypted audio/video decode, frame authentication, rekey and revocation still need end-to-end application tests. [Pinned media engine](https://github.com/devinkbrown/onyx/blob/d32dae705b199326cfe43a2b9664bd075488d577/src/lib/cadence-media/MediaEngine.ts) and [daemon boot mapping](https://github.com/devinkbrown/onyx-server/blob/9ce547ed1acb21ea820f71a07171020b3342fd81/src/daemon/config_boot.zig#L286-L287)

## Licenses

The vendored Onyx source is copyright Devin Brown and carries the GNU Affero General Public License version 3 or later. Its complete license is in [onyx/LICENSE](onyx/LICENSE). Keep that license and the upstream notices with distributions. When distributing a binary containing this engine, provide the corresponding source in accordance with the license. The TLS adapter retains its MIT notice. The group adapter, group protocol modules and their tests carry their individual AGPL-3.0-or-later notices.
