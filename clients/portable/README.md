# Comic Chat: Reinked: Qt, Mac and GTK clients

*Comic Chat: Reinked 3.0 is dedicated, with thanks, to all of the former MSN
staff, and especially to Koach and Stormy; every client's About box says so.*

This folder holds the clients beyond Windows: the Qt 6 client for Windows,
macOS, Linux and FreeBSD, the native Mac app (`native/macos`) and the native
GTK 4 app (`native/gtk`). The product name, version and dedication all of them
show come from [`version.h`](version.h).

The Qt 6 client combines the portable IRC backend with graphics and dialogue code shared with the original 2.5 Windows application. The native MFC application and Qt executable have separate UI and networking entry points. The sections below describe the shared engine and the features currently available in each client.

## Original comic engine

Live, echoed and replayed messages use the original English text-to-pose rules. CMake and Meson extract the eleven Windows STRINGTABLE entries when building. The MFC and Qt clients share the matcher, ordered emotion selection, registered body geometry, greedy speaker ordering and camera calculations. Actors retain previous neighbors and facing direction between panels. The order and facing of 100 test scenes match the unmodified MFC speaker ordering.

The build bundles 35 avatar editions and nine backdrops in `comic-chat-art.rcc`. Keep the bundle beside the executable or under `share/comic-chat`. The original 25 avatars and six additional Art Pack characters resolve by their original names. The pose dialog offers alternative Art Pack editions of Bolo, Cro, Denise and Lynnea. The local actor uses the selected edition and retains the original basename on IRC. Peers that receive an unqualified name use their base edition. Registered pose geometry, original palettes and masks, layer order and head anchors are preserved. The backdrop renderer uses the original camera crop and selects its registered detail plane when the physical output enlarges that crop.

Normal speech uses the original Woodring contour filters, beta spline, gap search and curved speaker tail. The portable library compiles the original `spline.cpp`, `splinutl.cpp` and `vector2d.cpp`. It produces the same 2,280 path points as 30 reference trajectories recorded from the original Windows GDI objects. Qt supplies Unicode text measurement and painting. The original cloud-width estimate, inter-balloon clearance, top docking and speaker-tail route exclusions govern placement. Speaker repetitions, failed fits and the original panel element limit start a new panel. A further 80 placement comparisons match native MFC. The Qt canvas also supports the classic whisper, thought and action styles. It uses the original 100-TWIP dash pattern and sampled trajectories, thought-tail ellipse placement and action-box bounds. Ninety special-style trajectories and thirty thought-tail ellipse sets were compared with Windows GDI recordings. The page uses the classic square panel sizing, row-major placement, forced breaks, speaker repetition, and five-body reaction rule. Long text is split across panels with the original 400-TWIP height allowance and continuation ellipses. Qt measures Unicode text and includes a sender/time label in each bubble, so line breaks can differ from GDI.

The receiver understands `# Appears as` announcements for bundled characters, IRCX `DATA <channel> CCUDI1 :#G…E…` and inline `(#G…E…RM…T…) ` display data. It applies exact pose indices to a recognized avatar and falls back to the original emotion/intensity selection rule for other avatars. Directed speaker placement uses the named recipients. A `<Chr>` message updates the actor in a panel without adding a speech balloon. Channel history accepts inline annotations and CTCP actions. The composer supports `/me` for an outgoing IRC action. **Send pose** lists the registered expression and gesture records for each bundled character. It sends a reaction, spoken line or thought using the original avatar announcement and annotated PRIVMSG format. The emotion wheel below the character preview picks an expression for your next line, as in the original: the eight faces around a neutral centre are shout, laugh, happy, coy, bored, sad, scared and angry.

**Text style** applies bold, italic, underline and the original 16-color palette to a selection or subsequent typing. Incoming and outgoing formatted messages use the native control-word decoder and encoder. Balloons retain the active format across word breaks and continuation panels. A link split between panels keeps its complete case-sensitive address. Click a web, mail or FTP link to open it, or use **Copy link address** on any recognized historical scheme. The Comic Chat wire carries literal URLs. Native and portable text layout share the classic ASCII whitespace boundaries. Qt adds Unicode shaping and a grapheme-safe break when a word exceeds the available width.

The first cell shows one of the 16 original titles and the registered AVB cast icons. The cast updates as members join, speak, change nick or leave. The Windows and Qt clients share the ranking, row limits, centering and font-height calculations. Qt requests the original 12-point bold Comic Sans MS face. Systems without that font use local font substitution. **Comic font** changes the typeface and reflows the transcript.

**Save comic as PDF** exports the title and conversation in the native centered print grid with page numbers, date and time. **Print comic** opens the system print dialog when Qt PrintSupport is installed at build time. A selected page range or reverse print order keeps the original physical page numbers. The PDF renderer draws each cell separately to retain the original bitmap mask operations. A paper size too small for one current cell produces an error.

## Window layout

The window follows the original client's layout. The menu bar has File, Edit, View, Format, Room, Member, Favorites, Window and Help. Below the icon toolbar, a tab bar switches between the server's **status** tab, which logs connection messages, and the room. The comic or plain-text transcript fills the left side, with the composer underneath: formatting buttons, **Send**, and **Think**, **Whisper** and **Action** buttons. On the right, the member list shows each person's character icon (a plain list in plain-text mode), with your own character below it and the emotion wheel at the bottom. The title reads *Network - #room*, using the network name the server announces. **File > New Connection** opens another window, so you can be on several servers at once, each with its own status tab.

**File > Connect** lists your saved servers; eshmaki.me and irc.koach.com are there to start, both over TLS on port 6697. irc.koach.com's certificate is issued for another name, so its entry accepts the certificate without verifying it (the connection is still encrypted); saved Koach entries from earlier versions move to TLS automatically. Choose one, or type an address, and press **Connect**. **Add** keeps the address you typed, under a network name you give it, and **Remove** deletes the selected entry. Sign-in, Onyx, certificate and typing settings are under **More options**. **Favorites > Add to Favorites** remembers the current server and room for one-click reconnection.

**View > Chat Bubbles** picks the balloon style: **Classic** (the original Woodring balloons), **Rounded**, **Square** or **Soft** (tinted with the theme's accent colour). **View > Theme** follows the system's light or dark setting, or forces either one. **View > Panels per Row** sets how many comic squares sit side by side: **Automatic** fits as many as the window allows (the original rule), or pick a fixed 1 to 6; a fixed count is reduced only when panels would become too narrow to read. With **Automatic**, **Small**, **Classic** or **Large Panels** sets how small a panel may get, and so how many columns a given width gives. These choices are remembered.

## Rooms, members, away and notifications

These match the original Windows client's Room, Member and Tools menus, in the Qt and GTK 4 clients alike.

- **Several rooms per connection.** Joining another room (`/join` or the Room List) opens it in its own tab beside the ones you are already in, instead of leaving them. Each room has its own comic page, plain-text transcript, topic, members and backdrop. When something happens in a room behind the one in front, its tab is highlighted. What you type, the member list, Room Properties and the member tools all follow the tab in front. Close a room's tab, choose **Leave**, or type `/part`, to leave the room in front; `/part #room` leaves another one. `/join` for a room you are already in switches to its tab. The Mac app does the same with a row for each room in its sidebar, under Rooms; a room with news is shown in bold, and **Leave** or `/part` leaves the room in front.

- **Room > Room List** (Ctrl+L) lists the server's rooms with their member counts and topics, busiest first. Type to narrow the list; double-click a room, or choose **Join**, to enter it. **Refresh** asks the server again.
- **Room > Room Properties** shows the room's topic and settings: topic locked to operators (+t), no outside messages (+n), moderated (+m), invitation only (+i), secret (+s), a room password (+k) and a member limit (+l). A room operator's **OK** sends the new topic and one MODE line with what changed; other members see the settings read-only.
- **Member** (and right-clicking a member) offers **Whisper**, **Get Profile**, **Identity (Whois)**, **Ignore** (again to stop ignoring), **Invite to Room** and, for room operators, **Make/Take Operator**, **Give/Take Voice**, **Kick** and **Ban** (a `nick!*@*` ban, then a kick, each with an optional reason).
- **Tools > Away** asks for a message and marks you away; the check mark follows the server's answer, and choosing it again brings you back. `/away` and `/back` do the same.
- **Tools > Notifications** keeps a list of people to watch. On servers with `MONITOR`, the client tells you when they come online or leave, with a desktop notification. It can also alert you, while the window is not in front, when someone says your name in the room or sends you a private message.
- **Help > Comic Chat Help** (F1) is a built-in guide that works offline; **Help > Commands** lists the slash commands and **Report a Problem** opens the issue tracker.

The GTK client also has **Edit** (cut, copy, paste, select all and **Find** in the text transcript), **File > Save Transcript** and `/msg`, `/whois`, `/invite`, `/topic`, `/kick` and `/list`. Private messages appear in its status tab.

On macOS the Qt app is a regular `Comic Chat Qt.app` bundle: the menu bar sits at the top of the screen, About and Quit are in the application menu, the toolbar merges with the title bar, and Cmd replaces Ctrl in shortcuts.

## System information: /sysinfo

Like mIRC's old moo.dll, **/sysinfo** says your system and client statistics in the room; it works the same in the Windows, Qt, GTK and Mac clients (`sysinfo.cpp`):

- **/sysinfo** gives the full summary in two or three lines: operating system and architecture; processor, cores and threads, clock and how busy it is; memory used; free space on the system disk; graphics; screen resolution and refresh rate; network traffic since boot; uptime; and the client: network, encryption, time connected, people in the room, and lines and bytes sent and received.
- **/sysinfo** followed by **os**, **cpu**, **mem**, **disk**, **gpu**, **screen**, **net**, **uptime** or **client** says just that part. **/uptime** is the same as **/sysinfo uptime**.
- Add **-l** to show the lines only to you, in the status window, without sending them. Outside a room, and in encrypted rooms, the lines are only shown to you.

Nothing is sent unless you type the command, and the lines never include the computer's name, your user name, IP or hardware addresses, serial numbers or file paths.

## Flood protection

`floodguard.cpp` is shared by the Windows, Qt, GTK and Mac clients. Incoming, it ignores a flooder's host for three minutes and says so once in the status window: more than 7 lines or 1600 bytes in 6 seconds, the same line 3 times in 20 seconds (after stripping colours, spacing and the pose annotation), the same line of 8 or more characters from 4 people in 20 seconds, 3 CTCP requests in 15 seconds, 3 nick changes in 30 seconds, or 4 joins and leaves in a minute. When the room gets more than 30 lines in 6 seconds, people who joined in the last minute are held back. Ignored people's messages and CTCP requests are dropped; their joins, leaves and nick changes still update the room.

Outgoing, lines are paced like the server's own penalty clock (2 seconds plus a little per byte, with 10 seconds of allowance), so a paste goes out a few lines at once and then about one line every two seconds. Protocol lines (PONG, CAP, history requests, typing) are never held.

**/flood** [on | off | list | clear], **/ignore** [nick or mask [minutes]] and **/unignore** nick, mask or all work in every client. The on/off choice is remembered. **Tools > Flood Protection...** (`qt_dialogs.cpp`, and the GTK and Mac windows) sets each limit and lists the ignores.

## Scripting

`scripting.cpp` (the manager), `msl.cpp` (the mIRC interpreter), `script_process.cpp` (Python, JavaScript, Java and Rust processes), `script_api.cpp` (each language's library), `script_sockets.cpp` (TCP/UDP/ArmorTLS sockets), `script_native.cpp` (opt-in `/run` and `$dll` plugins), and `armor_script_tls.h` (post-quantum memory-BIO TLS adapter) are shared by every client. The client hands the manager every line from the server after flood protection and every line the user types, and implements `comic_script::Host` (including `prompt`, `openDialog`, `updateDialog`, `closeDialog`, `topic`, member prefixes, and `createTlsSocket`) so scripts and plugins have full parity across Windows MFC, Qt 6, macOS AppKit, and GTK 4. **Tools > Scripts...** manages scripts and capability permissions (`sockets`, `/run`, `$dll`). See [docs/SCRIPTING.md](../../docs/SCRIPTING.md); `scripting_test` covers the interpreter, sockets, dialogs, `@window` drawing, permissions, process scripts, and macro conversion.

## Native interfaces: macOS (AppKit) and GTK 4

Two more front ends use each platform's own toolkit for every window, menu and dialog, and share one core with the Qt client: the IRC session (`native/irc_session.cpp`, ArmorTLS with post-quantum key exchange) and the comic engine (`native/comic_engine.cpp`), which runs the same page, balloon and pose code off screen and hands each window a finished picture. Both follow the original layout: icon toolbar with the remastered glyphs, **Status** and room tabs, comic or plain-text transcript with the composer and **Send**, **Think**, **Whisper** and **Action** buttons, member list with character icons, your character and the emotion wheel. Both have the Connect dialog with saved servers, **New Connection** for another server in its own window, **Favorites**, **Chat Bubbles**, **Panels per Row**, **Theme**, character and backdrop choice, and the TLS status (*TLS verified · post-quantum*).

- **`Comic Chat.app`** (`native/macos/main.mm`) is a native Cocoa app laid out the macOS way: a source-list sidebar (server status and the room), the comic page in the middle, an inspector with the people in the room, your character and the emotion wheel, a unified toolbar with the sidebar and inspector toggles, a Connect sheet, a Settings window (Command-comma), the system About panel, light and dark appearance, and settings in the user defaults. It connects through Network.framework, which races IPv6 and IPv4 (Happy Eyeballs), enables TCP_NODELAY and keepalive, and uses Multipath TCP when the server supports it. TLS trust comes from the system's anchor certificates.
- **`comic-chat-gtk`** (`native/gtk/main.cpp`) is a GTK 4 app for Linux and FreeBSD with a GMenu menu bar, GTK dialogs, the desktop's light or dark preference and settings in `~/.config/comic-chat/gtk.ini`. It connects with GIO's `GSocketClient` (Happy Eyeballs) and sets TCP_NODELAY and keepalive. TLS trust comes from the system PEM bundle or `COMIC_CHAT_CA_FILE`.

Both sign in to accounts (with a two-factor code when the account has one), show a room's recent history on servers with `draft/chathistory`, make **Room Call** calls in Onyx rooms with the Qt client's call engine (`native/room_call.cpp`, built when Qt Multimedia is found; hidden on non-Onyx servers), and connect again on their own after a dropped connection, back to every room that was open. On Onyx servers they read each room's encryption policy before you can speak. Both native apps support **Protected Onyx rooms** (`Room › Protected Room…` and `Room › Verify Onyx Devices…`), driving the Qt client's `ProtectedRoom` and `DeviceReviewDialog` off screen through `native/protected_bridge.cpp`; what you type in a required room is sealed for its verified members, and decrypted messages appear in a Protected conversation window. Protected rooms need password sign-in to an Onyx account over verified TLS. Room key backups go to `~/.local/share/comic-chat/room-key-backups` on Linux/FreeBSD and `~/Library/Application Support/Comic Chat/room-key-backups` on macOS. Both native apps also share the combined **Character & Background…** live-preview selector (`View › Character & Background…`), instant descriptive toolbar hover hints, message actions (right-click a message: Reply, React, Edit your own, Remove for Everyone…, Copy Text), **Advanced security** in Connect (client certificate SASL EXTERNAL and SHA-256 server certificate pinning), typing notices, Load Older Messages, Mark Room Read, Comic Font selection, Save Comic as PDF, Print, and voice controls. The GTK app additionally has Format menus inside its toolbar strip and View › Status Bar.

Both accept `--self-test DIR HOST PORT`, which connects to a test server, saves screenshots of each view into `DIR` and quits; CI runs it against `.github/scripts/native-fixture-server.py`. The GTK run also joins a second room, switches tabs and closes one, and fails if the tabs do not follow. `native_tls_test` runs the shared session over ArmorTLS against Qt's TLS server: two-factor sign-in, the room policy, history and one write per read.

## Toolbar and plain-text mode

The toolbar follows the original client's groups, left to right: session (**Connect**, **Join channel**, **Leave channel**); view (**Comic strip**, **Plain text**); people (**Send pose**, **Private messages**); room (backdrop, **Mark channel read**, **Load older messages**); Onyx (**Room call** when built with multimedia, **Protected Onyx room**, **Verify Onyx devices**); and output (**Comic font**, **Save as PDF**, **Print**). Hover over a button for its name. Text formatting is in the Format menu and beside the composer, and **About** is in the Help menu.

**Plain text** (Ctrl+Shift+T) is the counterpart of the original View > Plain Text. **Comic strip** (Ctrl+Shift+C) returns to the panels. Both views receive the room the whole time, so switching loses nothing. The transcript shows:

- speech as `Nick: text`, thoughts as `Nick thinks: ( text )`, whispers with their addressees, and actions as `* Nick does something`;
- the original bold, italic, underline, fixed-pitch, symbol and color formatting, and clickable web, mail and FTP links;
- joins, departures with their reason, removals, quits, nick changes and topic changes;
- history pages in order before live messages, and redactions as removals;
- a highlight on lines that mention your nick.

Pose-only reactions are not text and are left out, as in the original. Protected-room messages appear only in their own window and never in this transcript.

The strip above the transcript has **Find** (Ctrl+F, then Enter or F3 for the next match and Shift+F3 for the previous one, wrapping at the ends, with a match count), **Timestamps**, **Font…**, **Save…** (plain text or HTML) and **Clear**. Right-click for Copy, Select all, Copy link address, Find, Save transcript and Clear window. Typing in the transcript goes to the composer. In plain-text mode, **Save as PDF** and **Print** produce the transcript instead of the comic. The transcript keeps the latest 5,000 entries.

On servers with IRCv3 message tags, such as Onyx, right-click a message in the plain-text transcript to **Reply**, **React** with an emoji (choose it again to remove it) or **Edit** one of your own messages. Replies show the message they answer, edits show **(edited)** in both views, and reactions appear after the message with a count; hover to see who reacted. Press Esc in the composer to cancel a reply or edit. Channel operators signed in to an account can also choose **Remove for everyone**. The status bar shows who is typing. To keep your own typing private, clear **Let others see when I am typing** in the Connect dialog. Rooms that require end-to-end encryption get none of these, because the tags travel unencrypted.
The composer also takes slash commands: `/msg` (a nickname or channel), `/notice`, `/join`, `/part`, `/nick`, `/topic`, `/away`, `/back`, `/whois`, `/invite`, `/kick`, `/mode`, `/memo send <account> <message>` and `/quote`. Other commands, such as Onyx `MONITOR`, `MEMO LIST` or `TOTP STATUS`, go to the server as typed. `/help` lists them. The client keeps the commands it runs itself, such as `CAP`, `AUTHENTICATE` and `QUIT`. Server notices, standard replies (`FAIL`, `WARN`, `NOTE`), errors and results such as WHOIS and away status appear in the plain-text transcript and the status bar.
[IRCv3 typing](https://ircv3.net/specs/client-tags/typing) · [IRCv3 reply](https://ircv3.net/specs/client-tags/reply) · [IRCv3 react](https://ircv3.net/specs/client-tags/react)

## Onyx voice and video calls

With Qt Multimedia 6.4 or newer installed at build time, **Room call** joins the current Onyx room. The call window lists the available microphones, speakers and cameras and starts on the system defaults. The lists update when devices are added or removed and lock while the call is live. If a chosen device disappears before joining, the call does not start. Choose **Join with microphone and camera** to publish and view video. Closing the call window or choosing **Leave call** stops capture. The client also ends the call on disconnect, room change, removal, nickname or account change, or loss of the verified room policy. Operating-system device permissions apply. The Mac and GTK apps have the same calls under Room › Room Call….

The control connection uses verified ArmorTLS. The native UDP media stream uses directional HMAC-SHA256-128 authentication and **carries unencrypted audio and video**. The call dialog displays this before joining. Rooms requiring end-to-end encryption disable native calls. Onyx browser calls use a separate encrypted WebSocket media plane. Participants on that plane cannot hear or see native callers. Native peers need a reachable advertised media host and UDP port. See the upstream [native media contract](https://github.com/devinkbrown/onyx-server/blob/9ce547ed1acb21ea820f71a07171020b3342fd81/docs/reference/native-media-mac.md).

Comic Chat uses the pinned CadenceVox frame codec with 20 ms of 48 kHz mono audio per datagram and converts between this format and supported system device formats. Its CadenceVis video profile uses 80 × 60 RGB332 intra frames at up to eight frames per second. Each frame decodes independently after packet loss. Native peers need the same audio and pixel profiles. The desktop displays the most recently received video frame.

Install the Qt Multimedia development module and a working platform multimedia backend to build with calls. Common package names are `qt6-multimedia-dev` on Ubuntu, `qt6-qtmultimedia-dev` and `qt6-qtmultimedia-ffmpeg` on Alpine, and `qt6-multimedia` on FreeBSD. The Windows Qt installer calls the component **Qt Multimedia**. Without this module the client builds with text chat only.

`onyx_call_test` exercises signaling, device format conversion, device enumeration and device selection without opening a microphone or camera. `onyx_media_test` covers authentication, framing, codecs, ordering and malformed input. The live fixture runs both Qt call dialogs against the daemon, checks their endpoint negotiation, then transfers synthetic audio and video and verifies the decoded waveform and pixels. Provide a TLS server certificate for localhost and its issuing CA.

```sh
python3 tests/live_onyx_media.py --daemon /path/to/onyx-server --native /path/to/onyx_media_test --dialog /path/to/onyx_call_test \
  --cert localhost.crt --key localhost.key --ca ca.crt
```

## Current implementation

The `comic_chat_ircv3` library provides the following protocol components.

- A bounded parser for one IRC message line, including IRCv3 message tags,
  tag escapes, optional prefix, command, middle parameters, and trailing
  parameter. It supports the full 8191-byte server tag header plus a 512-byte
  IRC line. Untagged input retains the existing 8192-byte limit.
- A CAP 302 negotiator that collects multiline listings, requests configured
  capabilities within the IRC wire limit, waits for ACK or NAK, and sends END
  once. It follows NEW and DEL after registration and handles legacy servers
  that reject CAP or send a welcome without negotiating.
- A CRLF stream framer and a regression executable covering parsing and
  capability-state transitions in Debug and Release builds.
- `ircv3::Session`, the connection state machine for registration, the
  client's own nickname, the joined room and its members. It follows JOIN, NAMES,
  PART, KICK, NICK and QUIT, and compares names with the CASEMAPPING the
  registration server advertises. The Qt window renders its changes instead of
  tracking membership itself. A reconnect resets it, and history replay never
  reaches it.

On Linux and FreeBSD, `comic_chat_transport` exposes nonblocking IPv4 and IPv6
TCP sockets, an event-loop descriptor, partial reads and writes, and optional
monotonic I/O deadlines. The default connect deadline is ten seconds. System
DNS resolution is synchronous and can outlast that deadline. The loopback
regression test covers both address families, EOF and backpressure.

The Qt 6 preview uses asynchronous TCP and the statically linked Onyx ArmorTLS
v0.2.0 client (`devinkbrown/ArmorTLS`, synced from Onyx Server `0.13.0+8e945617ce8a`)
for TLS 1.3. ArmorTLS advertises `X25519MLKEM768` (`0x11EC`), `X25519`, `P-256`,
`SecP256r1MLKEM768` (`0x11EB`), and `SecP384r1MLKEM1024` (`0x11ED`) — sending initial
shares for the first three so ClientHello stays compact while supporting HRR to
NIST-curve PQ hybrids — and offers AES-256-GCM first. ArmorTLS v0.2.0 also brings
constant-time P-384 ECDH, ML-DSA & composite ML-DSA verification, PQ HPKE/ECH, CT v2,
strict ALPN, and validated path metadata. When a post-quantum group is negotiated, the
status bar reads **TLS verified · post-quantum**, and its tooltip names the key exchange
and cipher actually negotiated. Connections race IPv6 and IPv4 addresses
(Happy Eyeballs v2, RFC 8305: 250 ms apart, IPv6 first), and the winning socket
gets TCP_NODELAY and keepalive (60 s idle, 15 s interval); on Linux it opens
Multipath TCP first and falls back to TCP. The status tab says which address
family won. DNS resolution and socket I/O run through Qt, and a background
worker verifies the TLS handshake. On Windows, trust comes from the ROOT store and
Windows chain policy. macOS uses the roots its Keychain trusts. Linux and FreeBSD use their installed PEM CA bundles.
Set `COMIC_CHAT_CA_FILE` to a private PEM trust bundle to select its roots for
this application. Failed handshakes abort before IRC registration. Explicit
plaintext connections are also available. The client registers with `NICK`/`USER`,
answers server `PING`, joins one channel and sends and displays `PRIVMSG` text.
During registration, the preview
requests `message-tags`, `server-time`, `echo-message`, `batch`, `labeled-response`
and `draft/chathistory` when the server offers the required dependencies. Server
timestamps appear on received panels, and acknowledged echo-message makes the
server's echo the single visible copy of an outgoing channel message.
On joining a channel, the client requests up to 50 recent messages, subject
to the server's advertised limit. **Load older messages** retrieves earlier
pages using the first message's ID or server timestamp. The transcript merges
completed pages and suppresses repeated message IDs. Historical membership
events stay out of live channel state.

On a verified Onyx account connection, an operator's channel redaction removes
the matching message from the open conversation and its printable panels. The
client also removes matching protected views and cached ciphertext. After Onyx
confirms the SASL account, the client remembers the 2,048 most recently recorded
redactions for up to 30 days across connections and application restarts. Each
entry matches the TLS host and port, server name, confirmed account, channel
and exact message ID. Expired entries are pruned on the next writable login
or cache update. Entries contain timestamps and salted digests. Message
text, room names, account names and credentials are absent from the file.
The client hides incoming history pages if it cannot read the local index.
Closing the application and removing `onyx-redactions-v1.bin` from its local
application data directory clears the remembered redactions. Previously
exported files retain their original contents.
[IRCv3 capability negotiation](https://ircv3.net/specs/extensions/capability-negotiation) · [IRCv3 chat history](https://ircv3.net/specs/extensions/chathistory)

The connection dialog defaults to guest access. For an account, choose
**Account password (SASL SCRAM or PLAIN)** or **Onyx SASL session token** and
enter the account name and its credential. Both choices require
certificate-verified TLS. With a password the client prefers SCRAM-SHA-512, then
SCRAM-SHA-256, so the password itself never crosses the connection, and it
checks the server's signature before trusting the login. It falls back to PLAIN
when the server offers no SCRAM or has no SCRAM verifier for the account (Onyx
keeps those only in memory until the account next signs in). The client
completes registration only after the server confirms the chosen mechanism
succeeded. If an Onyx account has two-factor authentication, the client asks
for the 6-digit code from your authenticator app, sends `IDENTIFY` with the
password and code, and joins rooms only after the server confirms the
identification. Credentials are held for the current login and
are never saved in application settings. Onyx SASL session tokens authenticate
an account. Restoring a channel attachment with `SESSION RESUME` is a separate
server operation. [IRCv3 SASL](https://ircv3.net/specs/extensions/sasl-3.2) · [Onyx authentication mechanisms](https://github.com/devinkbrown/onyx-server/blob/9ce547ed1acb21ea820f71a07171020b3342fd81/docs/reference/commands/accounts-services.md)

**Client certificate** takes a PEM file with your certificate and its unencrypted private key: Ed25519, ECDSA P-256 or RSA. The client reads the file at each connection and sends the certificate when the server asks for one. Many IRC services sign you in by its SHA-256 fingerprint (CertFP). Choose **Client certificate (SASL EXTERNAL)** to sign in with SASL EXTERNAL, using the certificate as the only credential. The status bar shows **TLS verified** or **TLS not verified**. Its tooltip lists the server and client certificate fingerprints.

Some servers use their own certificate instead of one from a public CA such as Let's Encrypt. To trust such a server fully, enter its SHA-256 fingerprint in **Trusted server certificate**; colons, spaces and either letter case are accepted. The client then accepts that certificate, whatever its issuer, name or dates, and refuses any other. A match counts as verified TLS, so passwords, session tokens and every Onyx feature work as usual. The status bar shows **TLS verified (trusted certificate)**. Get the fingerprint from the server operator, or connect once with the option below and compare what the status bar shows with what the operator publishes.

**Accept invalid server certificates (not verified)** connects to a server whose certificate is self-signed, expired, for another name or from an unknown CA. The connection is encrypted, but nothing proves who is at the other end. Use it only for a server you control, and compare the server fingerprint in the status-bar tooltip with the one its operator publishes. On such a connection the client refuses passwords, Onyx session tokens and the Onyx room policy, and it turns off device review, protected rooms, calls, session attachments and other account features that rely on a verified server. SASL EXTERNAL still works, because the certificate signature is bound to this TLS session and cannot be replayed elsewhere.

For a reusable Onyx attachment, select **Remember this attachment until exit** when signing in. After disconnecting, select **Resume remembered attachment** and sign in to the same TLS host, port and account. The client accepts a local credential from the registered server, keeps it in this window's memory, and waits for Onyx to confirm the resume. The server restores the nickname and channel memberships. The client skips the connection dialog's channel on resume. Legacy credentials reuse the logical session. Composite local credentials restore the selected physical attachment. A declined or timed-out resume disconnects and leaves the credential available for a manual retry. Closing the window discards it. Cross-node mesh credentials and unattended reconnect remain open.

With a locally built Onyx daemon and the Qt tests, run `python tests/live_onyx_attachment.py <onyx-server> <qt_irc_test>` from `clients/portable`. The test starts disposable loopback nodes for legacy and composite credentials. It checks the restored room and identity, incoming and outgoing sibling-message copies, read-marker updates and rewind.

On authenticated TLS connections the Qt client negotiates `onyx/session-sync` and `onyx/bouncer` when available. **Private messages** shows incoming user messages and the original sender and recipient of copies delivered to sibling sessions. Select a message to reply or enter one nickname in **To nickname**. When the server supplies account tags, a reply to a sibling copy selects the other participant. For an ambiguous copy, select the sender or recipient cell explicitly. The inbox uses the server echo when available, and keeps the latest 256 messages in memory until disconnect. Selecting an unread message clears its unread flag and advances the peer's account read marker when the server provides a timestamp and supports read markers. **Mark channel read** records the timestamp of the newest delivered room message. On a later join, Onyx can rewind up to 64 retained messages after that account's marker. The client combines the rewind with requested channel history and recognizes overlapping message IDs.

The Qt preview requires Qt 6 Widgets and Qt 6 Network. Automatic reconnect and complete channel rosters remain unfinished.

## Build and run the test

Requirements: CMake 3.25 or newer, or Meson with Ninja, and a C++ compiler with
the C++26 features needed by this source. The core and tests need no third-party
libraries. The optional graphical preview requires Zig 0.17.0, Python 3 and Qt 6 Widgets (6.2 or newer) and
is included automatically when Qt is available; a missing Qt installation does
not prevent building the core. On Linux and FreeBSD, installing the preview also
installs a desktop application entry. When GTK 4.10 or newer is found (for example
`libgtk-4-dev` or FreeBSD's `gtk4`), the build adds `comic-chat-gtk` and its desktop
entry too.

Put Zig on the build PATH or provide its executable with `-DARMOR_ZIG=<path>`
in CMake or `-Darmor_zig=<path>` in Meson. Cross-builds also require the Zig
target triple in `ARMOR_TARGET` or `armor_target`. The linked TLS engine and
source distribution information are in [armortls](../../armortls/README.md)

From this directory:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
```

To build just the core without probing for Qt, configure with
`-DCOMIC_CHAT_BUILD_QT_APP=OFF`.

`server_compat_test` runs the shared IRC core against a real daemon:
`server_compat_test 127.0.0.1 6667 <unrealircd|solanum|inspircd> <extban>`.
The `IRC server compatibility` workflow builds UnrealIRCd 6, Solanum and
InspIRCd 4 with `.github/scripts/server-compat.sh`, starts each on 127.0.0.1
with the configuration in `tests/servers/` and runs it.

To install the Qt preview on Linux or FreeBSD,
run `cmake --install build --prefix <prefix>` after building.

On macOS 12 or later, install the tools with Homebrew (`brew install qt ninja`),
put Zig 0.17.0 for your Mac's architecture on the PATH, and build with the
Xcode command-line tools' compiler:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$(brew --prefix qt)"
cmake --build build
open "build/Comic Chat.app"         # native AppKit app
open "build/Comic Chat Qt.app"    # Qt app
```

Each bundle carries its icon and the artwork in `Contents/Resources`. To give
them to someone else, run `"$(brew --prefix qt)/bin/macdeployqt"` on each bundle;
the native app also needs Qt's `platforms/libqoffscreen.dylib` in
`Contents/PlugIns/platforms` (it draws the comic page with Qt off screen). Then
sign them (`codesign --force --deep --sign -` for an ad-hoc signature). The macOS
CI job builds a disk image with both apps this way.

For a Visual Studio multi-configuration generator, select the same configuration for build and test.

```sh
cmake --build build --config Debug
ctest --test-dir build -C Debug --output-on-failure
```

On Windows, the Qt preview needs Qt's DLLs and platform plugin beside the executable.
Deploy them with the Qt kit used to configure the build:

```powershell
cmake --build build --config Debug
./scripts/deploy-qt-windows.ps1 `
  -Executable ./build/Debug/comic-chat-portable.exe `
  -QtBin C:/Qt/6.8.3/msvc2022_64/bin
```

The script detects Debug versus Release from the executable's Qt DLL imports. Set
`-BuildMode Debug` or `-BuildMode Release` to override detection. For a
single-configuration generator or Meson, pass the corresponding executable path
(for example `build/comic-chat-portable.exe`). It uses `windeployqt` to place the
matching Qt runtime DLLs, the Windows platform plugin, the offscreen platform plugin
used by the Qt test, and the MSVC runtime beside the executable. Copy or zip the
entire deployed output directory when distributing
the app; launch the executable directly from that directory. For CMake, the kit
path can be read from `Qt6_DIR` in `build/CMakeCache.txt` (the `bin` directory is
three levels above `lib/cmake/Qt6`).

Meson with Ninja:

```sh
meson setup build-meson --buildtype=debug
meson compile -C build-meson
meson test -C build-meson --print-errorlogs
```

Meson uses `-Dqt6_app=disabled` to skip Qt detection, `enabled` to require Qt,
or `auto` (the default) to build the preview when Qt 6 Widgets is available.

These are the intended build and test workflows. They are not a claim that
every compiler/generator combination has been validated.

## Onyx support status

The Qt client and original MFC client detect an Onyx capability in CAP LS or NEW. Choosing the Onyx room policy option explicitly also covers servers that withhold vendor capabilities. That option requires TLS. Use it when configuring a known Onyx server. Both clients obtain the live server identity from registration and check the selected room's security posture through the verified ArmorTLS connection.

On joining an Onyx room, the client enters IRCX mode and queries `PROP #room SECURITY,encryption-policy`. The server's computed `SECURITY` property must explicitly report `off` or `optional` before a new ordinary room message can be sent. If the stored property is also present, the values must agree. An unknown or required policy locks sending. Live property notifications revoke an existing permission, including when a reply to an older query is still arriving. The classic client applies the check separately to its open rooms. Both render unavailable encrypted records as `[Encrypted room message]`.

The authenticated read describes the server's current view. IRCX numerics 818 and 819 omit mesh signatures, revisions and signing keys. A server-side change can precede delivery of its notification to the client. The client checks the last confirmed state and discards unsent application output on observed revocation. Already transmitted bytes cannot be recalled. The pinned [Onyx client contract](https://github.com/devinkbrown/onyx-server/blob/9ce547ed1acb21ea820f71a07171020b3342fd81/docs/reference/protocol/onyx-client-contract.v2.json) specifies the additional authenticated group sessions required to send to encrypted rooms.

**Verify Onyx devices** is available after signing in over verified TLS. To verify another account, look up its devices, select its registered ID and enter the SHA-256 signing fingerprint supplied by its owner over an independent channel. Reviews last for the current connection. A complete directory response is required. Logout and disconnect clear the review.

Choose **Enroll this device** to keep a stable account-specific identity in Windows Credential Manager, the macOS login Keychain or a desktop Secret Service. Linux and FreeBSD builds discover libsecret 0.19 or later at build time. The OS credential store must be available to enroll. The client stores the key before sending its public ODD1 record to the selected server. **Show local device** displays its public ID and signing fingerprint. **Retire this device** confirms the server's deletion and an updated directory before erasing local keys. An interrupted retirement can be retried after reconnecting to the same endpoint and account.

The native group engine verifies signed OGC1-v2 controls against reviewed devices, checks the OGCMT2 chain and roster, opens OGW1 welcomes addressed to the local device, and seals ONYXROOM1 messages. The Qt client offers protected text and comics after explicit device and room review. The original MFC client keeps required-room composition locked. Media in required rooms also remains locked. [First-party group protocol](https://github.com/devinkbrown/onyx/blob/d32dae705b199326cfe43a2b9664bd075488d577/docs/protocol/group-e2ee-c1.md)

Both users enroll their own devices and compare SHA-256 signing fingerprints over an independent channel. **Protected Onyx room** uses the same configured network ID on both clients. A room operator creates a required room, chooses a passphrase for the encrypted backup and starts its first epoch while alone. When a member joins, the operator reviews the full device roster and rotates the key. The joining member independently compares the operator fingerprint, epoch and commit hash before approving the checkpoint. Each send refreshes room membership, operator authority and all registered devices. A lost connection, cancelled unlabelled request or unverified roster can require another review or reconnection.

The printable transcript shows a placeholder. Successfully opened messages use a separate, transient comic view. A bounded ciphertext cache holds up to 128 messages and 384 KiB for the selected room and physical account connection. **Refresh encrypted room history** requests the server's recent page. The client can open current-epoch messages after approval, including messages received while reviewing membership. Onyx history can omit sender account tags. Such messages display under **Room history** after group authentication. The client uses the same authenticated nonce check for history and live messages. Credential release and identity or trust changes dispose of the private view. For an earlier epoch this device accepted during the current room session, select its encrypted backup file, enter the past epoch and backup passphrase, and choose **Verify past-epoch backup**. Compare the original operator's signing fingerprint through an independent channel, enter it and choose **Open verified past-epoch history**. This opens retained ciphertext in a separate **Recovered room history** window. Backup verification supports the first-party ONYXGBK1 device format and ONYXGBK2 portable same-account format. It requires the original signed receipt among the room's 128 most recent accepted epochs and a currently verified room key. Closing the connection or changing rooms discards these in-memory receipts. A prepared import expires after five minutes. Imported historical keys serve only the history window.

The native group regression covers three devices, signed forks, welcome reordering, peer removal and replay. The local `tests/live_onyx_group.py` fixture takes a pinned daemon executable, the native test binary and a test TLS chain. Its `--qt-client-test` option runs two actual client windows through enrollment, cross-verification, rotation, checkpoint admission, concurrent sends, redacted printing data, server history recovery and retirement. `tests/upstream_backup_test.mjs` takes the native test binary and a checkout of the pinned first-party client. It verifies native-to-reference and reference-to-native backup recovery, signed-receipt and account binding, authenticated message opening, input bounds, tampering and preservation of the live epoch.

## Remaining work

- Expand interoperability coverage against live IRCv3 and Onyx servers.
- Define the portable client's architecture and supported platforms, then add
  transport, registration, authentication, and application layers.
- Implement the capability behaviors the client actually supports; do not
  request capabilities solely because a server advertises them.
- Add an Onyx integration against the current client contract, including its
  transport and security requirements, before claiming Onyx support.
- Decide how this component is packaged and whether it will eventually replace
  or coexist with any parts of the MFC client.
