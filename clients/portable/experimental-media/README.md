# Qt media owner integration experiment

This standalone Qt Core target connects asynchronous media producers to the checked Onyx media ABI. Each session owns one authenticated two-party physical connection, one network endpoint, and one playback endpoint. The normal desktop client build has no dependency on this target.

## Host contract

Create the session on the Qt thread that owns both endpoints. Keep those objects on that thread for their whole lifetime. Bind a fresh connection ID to the verified TLS socket, preserve physical wire order, and pass every authority line and its sequence to `event` on that thread. A matching-connection authority callback arriving on the wrong thread retires the session. Use the independent signed directory and attachment confirmation required by the ABI. Invalidate the session when a transport disconnects, either endpoint changes, the device is released, or authority is withdrawn. A new physical connection requires a new session and independent admission.

A worker snapshots the current generation before asynchronous capture, encode, or receive work begins. It may call `seal` and `receive` on a background thread. Each direction accepts up to four opaque receipts and one simultaneous producer. Queue saturation is rejected before encryption or replay commitment. The ABI enforces its own payload and memory limits. Source buffers passed by a producer belong to that producer and must be erased by it. The seam stores receipts in its queues.

Capture the **same worker** when scheduling endpoint readiness. A worker can request one queued Qt wakeup per direction. Each wakeup attempts one packet. A pending wake or overlapping producer returns `Busy`. A host can instead call `sendOne(worker)` or `playOne(worker)` at synchronous endpoint readiness. A failed nonblocking ABI take may need a later readiness event. Queueing a fresh worker from a previously posted callback would discard that callback's generation binding.

The final take checks the original worker, active physical owner, current generation, and ABI receipt. The endpoint receives one borrowed packet and its authenticated metadata synchronously. It must consume both before returning. An endpoint failure retires the owner. The seam wipes its temporary writable allocation before acknowledging a completed handoff. The network endpoint must format and submit offers, wraps, and datagrams on its bound socket. A playback backend must decode or render the admitted codec bytes on its bound device. The host must enforce bounded downstream buffering, propagate cancellation, and purge any copies or decoder state it owns.

A lifetime cancellation handle may be used from another thread. `request()` rejects further work immediately upon acquiring the state lock and retires the native owner. It returns `Pending` if retirement or a synchronous handoff already claimed by the endpoint is still running. Wait for `complete()` before reusing or rebinding downstream resources. Do not block the endpoint thread waiting for that acknowledgment. Cancellation can wait on an in-progress native crypto operation. This interface has no hard real-time latency guarantee. Previously accepted socket bytes, audio already played, and OS or device buffers require separate host handling.

The native authority lease lasts at most 30 seconds from bootstrap. A Qt timer checks it and native final takes independently check the monotonic deadline. The pinned daemon may inform only the device owner of a directory retirement. The other peer can retain its prior authority until its local lease expires. The device history and companion checkpoint cannot detect coordinated rollback of both files without an independent anchor.

## Verification

Build the ABI and the fixture codec from `armortls/media_abi.zig` and `armortls/cadence.zig` with the project's Zig compiler in ReleaseSafe mode. Configure this directory as an independent CMake project with Qt 6 Core, passing `MEDIA_ABI_LIBRARY` and `CADENCE_LIBRARY` as absolute paths to the linkable libraries. For shared builds the native libraries and Qt Core must also be on the runtime library path. Run CTest for the affinity violation, queued callback destruction, session replacement and stale worker checks.

To run the two-process integration scenario, use `clients/portable/tests/live_onyx_media_handshake.py` with the pinned daemon, first-party client, TLS fixture, `--owner-peer <qt_media_live_peer>`, and `--qt-seam`. Run the five `--owner-ending` cases `leave`, `mute`, `cap`, `policy`, and `device`. The test peers use public fixture identities and explicit fixture attachment confirmation. Node owns the real verified WSS connections and performs the network handoff from the private test pipes. The Qt endpoints check submitted packet metadata and decoded synthetic output. The test-only build can inspect each zeroed scratch allocation immediately before it is freed. The standalone `onyx_media_seam` library contains no observer.

The live scenario covers independent signed offers, two group epochs, both directions, 960 audio samples, 4,800 video pixels, replay rejection, queue bounds, and a queued Qt callback held across rotation. It parks network and playback deliveries before revocation. The leave scenario also holds an endpoint write open while another thread requests cancellation and verifies the two-phase acknowledgment.

Desktop socket integration, real capture, playout and video presentation, user-facing device and attachment trust, downstream buffer cancellation, production identity custody, and independent rollback anchoring remain open. The real relay fixture exercises synthetic media. It provides no physical-device or released encrypted-calling coverage.

### Native ArmorTLS WebSocket transport prerequisite

The standalone experimental CMake project accepts `-DONYX_MEDIA_ARMOR_WSS=ON` and
`-DARMOR_TLS_LIBRARY=<compiled comic_chat_armortls library>`. This builds
`onyx_media_wss` and `qt_media_wss_probe`. The default build omits both.

`MediaWss` owns one single-use TCP connection on a dedicated Qt worker thread.
It uses the client's existing ArmorSession for TLS verification, including its
system root policy or explicitly configured COMIC_CHAT_CA_FILE. The HTTP
upgrade binds a fresh challenge, an exact media subprotocol and the requested
host. Before allowing application messages, the worker requires SASL PLAIN over
verified TLS, confirmation of the exact account and nickname in numeric 900,
numeric 903 and the matching server welcome. Credentials belong to the caller.
The capability exchange checks the complete server listing and acknowledgment,
including their addressed target. A server logout, conflicting account report,
self nickname change or loss of either required capability retires provisional
authentication. The worker checks the remaining IRC lines in the welcome frame
before returning success.
The current registration profile supports ASCII identifiers up to 32 bytes
and a password of up to 250 bytes. The endpoint is the Onyx root path.

Each operation takes an absolute deadline. Only requestCancel is cross-thread.
Wait for the worker to return before destroying it. Cancellation is cooperative
during OS trust-store access, cryptographic operations and socket I/O. Callers
must use a dedicated worker without reentrant application callbacks during DNS
and TCP connection setup. A successful send means the local TCP writer flushed
its bytes. A received WebSocket Close is authenticated by ArmorTLS. The peer
can close TCP before the best-effort TLS shutdown alert is delivered.

After registration the connection owner must process every IRC control, including
the lines delivered after the welcome, in arrival order before handing media to
another component. On an account, nickname, capability, device, membership or
policy change the owner must withdraw pending work and retire the appropriate
session. Account boundaries include directed 900/901 numerics, self ACCOUNT or
NICK, and the pinned daemon's directed account-identification notice. A CAP DEL
can remove required capabilities. The transport's generic send method does not
arbitrate those grants.
The owner must also restrict account-changing outgoing commands on this socket.
The standalone probe owns this lifecycle only for its short authentication and
PING test. A production media owner is still required.

The SASL encoder overwrites its temporary plain, Base64 and command buffers.
The calling code owns the supplied password and received message bytes. The
Qt and ArmorTLS receive buffers and operating-system buffers have separate
lifetimes. Complete erasure of received registration/control data was not measured.

The receiver accepts fragmented text and binary messages up to 4 MiB including
all fragments, validates text and close reasons as UTF-8 and processes control
frames between fragments. It caps the upgrade header at 8 KiB, Qt's socket
read buffer at 64 KiB, and each ArmorTLS input or write chunk at 16 KiB.
During registration it admits only text data frames and limits each assembled
message to 16 KiB before reading an excess payload.
Each outgoing frame has a fresh system-generated mask. There are no extensions
or compression. One caller-owned output message may remain after handoff.

Run clients/portable/tests/armor_wss_frames.py with --probe, --cert, --key and
--ca for the isolated TLS framing checks. The existing live_onyx_media_handshake.py
accepts --armor-wss-probe with its normal pinned-daemon and certificate arguments.
This run covers authentication and IRC ping over the real daemon. The separate
two-owner encrypted-media scenario still uses its Node driver. Connecting native
transport delivery to authority serialization, revocable final handoff and real
audio/video endpoints remains release work. Transport verification does not
establish a device identity or protect restored host state.
