# Comic Chat: Reinked 3.0

*This release is dedicated, with thanks, to all of the former MSN staff, and
especially to Koach and Stormy.*

## Updated in 3.0.2

- **ArmorTLS v0.2.0 post-quantum encryption**: upgraded the bundled ArmorTLS
  engine to hybrid post-quantum TLS 1.3 (`X25519MLKEM768`,
  `SecP256r1MLKEM768`, `SecP384r1MLKEM1024`) while preserving Comic Chat's
  device directory, CadenceVis delta, and CadenceVox ADPCM modules plus leaf
  certificate SHA-256 pinning and RFC 6066 IP literal SNI handling.
- **Full cross-platform scripting & plugin parity** (Windows MFC, Qt 6, macOS
  AppKit, GTK 4):
  - Built-in mIRC interpreter now supports `dialog` tables (`/dialog`, `/did`,
    `/didtok`, `$dialog`, `$did`, `$didwm`, `$didtok`, `$dname`, `$devent`,
    `on *:DIALOG:`), `$input(...)` prompts, `on *:PARSELINE:`/`/parseline`,
    non-blocking TCP/UDP/ArmorTLS sockets (`/sock*`, `$sock*`), `@window` text
    buffers and offscreen RGBA `/draw*` picture buffers with BMP `/drawsave`,
    and opt-in `/run` and `$dll`/`$dllcall`/`/dll` native plugin loading.
  - Python, JavaScript, Java, and Rust helper libraries gained `menu`,
    `prompt`, `dialog_open`/`dialog_update`/`dialog_close`/`on_dialog`,
    `members`, `topic`, `state`, and `timer`/`stop_timer`.
  - All 5 popup menu kinds (`menubar`, `nicklist`, `channel`, `query`, `status`)
    and per-folder `<scripts>/.permissions` toggles (`sockets`, `/run`, `$dll`)
    are wired into every client's Scripts dialog and `/script permissions`.
- **Combined Character & Background live-preview selector** across Qt, macOS,
  and GTK (`View › Character & Background…`) with live pose/emotion preview,
  searchable character and backdrop lists, thumbnail previews, Randomize, and
  `.avb`/`.bgb` import. Backdrop selection persists across restarts.
- **Full feature parity on macOS AppKit**: added Protected Onyx rooms and
  device verification, Advanced TLS (client cert PEM, SASL EXTERNAL, SHA-256
  pinning), typing notices, IRCv3 replies/reactions/edits/redactions, Load
  Older Messages, Mark Room Read, Give/Take Voice, Comic Font, and Save Comic
  as PDF.
- **Comic strip & art polish**:
  - Capped close-up zoom (`1.25×`) in `classic_panel::layoutBodies()` so torsos,
    arms, and gestures stay framed on every platform.
  - Fixed **Koach** avatar neck alignment (`koach.avb`, 6 `faces2` anchor
    offsets adjusted while preserving lossless 8× JPEG XL planes).
  - Bundled 8× paintings losslessly recompressed as JPEG XL (`CCHAT-X3`).
- **UI polish & identity**:
  - Configurable **Full name** and **Ident** in every client (Connect dialog
    on macOS, GTK 4, and Qt 6; **Options › Personal Info** on Windows MFC,
    saved across sessions and used in `USER` registration).
  - Exact version conformity (`3.0.2`) across every About screen, bundle
    metadata, Windows file properties, `/sysinfo`, and CTCP `VERSION` reply.
  - Instant descriptive hover hints in the toolbar tooltips and status bar on
    macOS, Qt, and GTK.
  - Fixed the padlock Query button leaving the bottom status bar stuck on
    `"Choose a member first"` (transient status flashes auto-clear, and Query/
    Whois/Ignore prompt when no member is selected).
  - **Room Call** is now hidden on non-Onyx servers across all four clients.

---

Comic Chat: Reinked 3.0 is the first release under one name and one version
across every client. It brings the 1996 comic-strip chat client to Windows,
macOS, Linux and FreeBSD, with remastered art, modern secure IRC and native
interfaces.

## Clients

| Client | Platforms | What it is |
|---|---|---|
| `CChat.exe` | Windows x64 | The original 2.5 MFC client, modernized. |
| Comic Chat Qt | Windows, macOS, Linux, FreeBSD | Qt 6 client on the original engine. |
| `Comic Chat.app` | macOS | Native AppKit app. **New.** |
| `comic-chat-gtk` | Linux, FreeBSD | Native GTK 4 app. **New.** |
| Classic 1.0 | Windows x86 | The 1996 client on current Windows. |

Every client reports itself as **Comic Chat: Reinked 3.0** in its About box,
its IRC real name and, for the Windows client, its CTCP VERSION reply and file
properties.

## New in 3.0

### Native Mac and GTK apps

- **`Comic Chat.app`** is built with AppKit and laid out the macOS way: a
  source-list sidebar with the server status and the room, the comic page and
  compose bar in the middle, and an inspector with the people in the room, your
  character and the emotion wheel. It has a unified toolbar with the sidebar and
  inspector toggles and a Comic/Text switch, a Connect sheet, a Settings window
  (⌘,), the system About panel and light and dark appearance. It connects
  through Network.framework.
- **`comic-chat-gtk`** brings the original layout to GTK 4: icon toolbar,
  Status and room tabs, comic or plain-text transcript, member list with
  character heads, your character and the emotion wheel.
- Both share one core with the Qt client: the IRC session and an off-screen
  comic engine that runs the same page, balloon and pose code.
- Both sign in to accounts (Onyx accounts, or any server with SASL): enter
  the account and password in the Connect dialog. SCRAM-SHA-512 or -256 is
  used when the server offers it, then PLAIN, and only over TLS with a
  verified certificate. The account is saved with the server; the password
  never is. An Onyx account with two-factor sign-in asks for the code from
  your authenticator app once the password has been accepted.
- **Room calls** (Room › Room Call…) in Onyx rooms, using the Qt client's
  call engine: pick the microphone, speaker and camera, then join with the
  microphone or with the camera too. As in the Qt client, the media travels
  unencrypted over UDP, the window says so, and rooms that require
  end-to-end encryption have no calls.
- **Room history**: on servers that keep it (`draft/chathistory`), a room's
  recent messages appear above the live ones when you open it.
- The GTK 4 app catches up with the Qt client's everyday tools:
  - **Window › Private Messages**: a conversation with each person, with
    unread marks and a reply line; members' **Private Message…** opens one.
  - **Typing notices**: "Lynnea is typing…" above the composer, and your own
    typing shared with the room (Tools › Let Others See When I Am Typing).
  - **Room › Load Older Messages** and **Mark Read** (`draft/read-marker`,
    for your other devices when you are signed in to an account).
  - A **Format** menu: bold, italic, underline, text color and clear
    formatting, around the selection or from the cursor on.
  - **File › Save Comic as PDF** and **Print Comic**, the whole page over as
    many sheets as it takes; **View › Comic Font**, **Member List** and
    **Status Bar**; **Favorites › Clear Favorites**.
- On Onyx servers the apps read each room's encryption policy before you can
  speak in it. In the Mac app a room that requires end-to-end encryption says
  so and stays read-only; protected rooms need the Qt or GTK client.
- The GTK app now matches the Qt client on everything it was missing:
  - **Protected (end-to-end encrypted) Onyx rooms**: **Room › Protected
    Room…** and **Room › Verify Onyx Devices…** run the Qt client's protected
    room and device review (enroll or retire this device, review members and
    their devices, create a required room, rotate the room key, accept an
    operator's checkpoint, recover past-epoch history from an encrypted
    backup). What you type in such a room is sealed for its verified members,
    and decrypted messages appear in a Protected conversation window. Sealed
    text is never shown as text: the room shows "[Encrypted room message]".
  - **Message actions**: right-click a message to **Reply** (quoted above the
    composer), **React** with an emoji, **Edit** your own (Esc cancels),
    **Remove for Everyone…** (room operators, signed in) or copy its text.
    Edits, reactions and removals from others update the line.
  - **Connect › Advanced security**: sign in with a **client certificate**
    (SASL EXTERNAL, a PEM file with the certificate and key), and **trust a
    server's certificate by its SHA-256 fingerprint** for a server with its
    own certificate. A mismatched fingerprint closes the connection; the TLS
    label's tooltip shows both fingerprints.
- The macOS download is a DMG holding both `Comic Chat.app` and
  `Comic Chat Qt.app`.

### Comic page

- **Panels per Row** in every client (View menu, and Settings on the Mac):
  Automatic fits as many whole panels as the window allows, as the original
  did, or choose 1 to 6. **Small**, **Classic** and **Large** panels set how
  small an automatic panel may get. A fixed count is reduced only when panels
  would become too narrow to read.
- **Chat bubble styles**: Classic (the original Woodring balloons), Rounded,
  Square and Soft.
- **Remastered heads everywhere**: member lists and title-panel casts use the
  remastered colour faces.
- **Room backdrops and profiles, as in the original**: the Qt, GTK and Mac
  clients now speak the rest of the original's comic data. They tell the room
  your character when you join, and a room operator can give everyone the
  same backdrop with **Room > Send Backdrop to Room** (backdrops from anyone
  else are ignored, as before). A room's backdrop stays with the room: leaving
  brings back your own, and it never turns into a panel, even in room
  history. Set **Tools > Your Profile** and use **Get Profile** on a member to
  read theirs. Older Comic Chat clients understand all of it.

### Look and feel

- Light and dark themes, following the system or forced either way, with theme
  colours in every window and dialog.
- Modernized dialogs, a redesigned Connect dialog with saved servers, and one
  window per server, titled *Network - Room*.
- **Rooms in their own windows** in `CChat.exe`: drag a tab off the tab bar
  (or choose **Move to New Window** on its menu) and the room opens in a
  window of its own, with its own taskbar button. Drag that window's title
  back onto the tab bar, or choose **Move Back to Main Window** on its window
  menu, to make it a tab again. Closing the window leaves the room, as closing
  its tab does; the main window always keeps at least one tab. Room windows
  have the program's icon and the same title bar and backdrop as the main
  window.
- **Rooms are tabs** in `CChat.exe`, the way current Windows programs work:
  a room always fills the main window under its tab, and is never shown as a
  small window inside it with the old-style caption, minimized to an icon,
  cascaded or tiled. The **Window** menu now has Next Tab (Ctrl+Tab),
  Previous Tab (Ctrl+Shift+Tab), Move to New Window, Move All Back to Main
  Window, and every room, including those in windows of their own. Closing the
  status tab shows the next tab instead of minimizing it.
- **Several rooms at once** in the Qt, GTK and Mac clients: joining another
  room opens it in a tab (a sidebar row on the Mac) of its own and keeps you
  in the rooms you were already in.
  Each room keeps its own comic page, transcript, topic and members. A room
  behind the one in front marks its tab when something happens there. What
  you type, the member list and the Room menu follow the tab in front.
  **Leave** and `/part` leave the room in front (as does a tab's close button
  in Qt and GTK); `/part #room` leaves another one. Joining a room you are in
  just switches to it.
- **Tab menus** in `CChat.exe`: right-click a tab for
  Move to New Window, and Room Properties, Leave Room and Leave Other Rooms
  for a room, or Room List for a server's status tab.
- Remastered toolbar glyphs, emotion wheel and app icons in every interface.
- Disabled toolbar buttons are drawn faded and greyed instead of dithered, so
  they no longer look blurry.
- The Windows clients call themselves Comic Chat everywhere: the window
  title, About box and messages no longer say Microsoft Chat.
- **Windows 11 in `CChat.exe`**:
  - **Mica** behind the title bar, with the menus, title and caption buttons
    drawn over it. Dialogs use Windows 11's lighter backdrop behind their
    title bars. Mica is the new default title bar (Theme Settings > Title
    bar). On Windows 10, and in high contrast, Windows' own title bar is used.
  - **Segoe UI Variable**, Windows 11's typeface, in dialogs, menus, tabs and
    the member list.
  - **Windows 11 menus**, in light and dark: rounded corners, roomy rows
    with a rounded highlight, smooth check marks and arrows, and shortcut
    keys in a quieter colour.
  - **Windows 11 dialogs**: buttons sit on a footer band below a lighter
    content area; text boxes and lists have rounded frames, and a text box
    shows an accent underline while you type in it; drop-down lists look like
    Windows 11's, with a chevron. Buttons, check boxes and radio buttons have
    smooth, anti-aliased corners.
  - The comic, member list and compose panes have rounded frames, and the
    compose box shows an accent underline while you type in it.
  - The title bar's menus are drawn in full-strength text whenever the window
    (or one of its own windows) is in front; they no longer look faded while
    you use the program. The window's title is centred in the title bar, in a
    quieter colour, instead of sitting against the menus.
  - Dialogs no longer have the old **?** button, which opened help files
    current Windows cannot show, nor a Help button in the font dialog.
  - Tidier dialogs: Edit Rule and Customize Theme keep their controls inside
    their frames with even margins; Create Chat Room and Room Properties
    close the gap a hidden option left and show **No whispers** (greyed
    unless the server supports it); the User List's status line sits above
    its buttons, as in the Chat Room List.
  - **Message windows of its own**: every message and question the program
    shows (a server that can't be reached, a file that can't be opened,
    confirming a deletion and so on) appears in a window drawn like the rest
    of the program, in light or dark, with a round status mark in the theme's
    colours and its buttons on a footer band, instead of the old Windows
    message box. Long messages scroll, and Ctrl+C copies the message, as it
    did before.
  - **New help.** Help > Comic Chat Help (F1) opens a new guide to the
    program, written for this version and kept beside `CChat.exe` in its
    `Help` folder: getting connected, servers and sign-in, rooms, talking,
    members, the comic and text views, characters, options, appearance,
    automation, flood protection, scripts, Onyx, every command and keyboard
    shortcut, and troubleshooting. It follows Windows' light or dark mode,
    works offline, and F1 in a dialog opens the page about that dialog.
  - Tooltips with Windows 11's rounded corners.
  - When a whisper, or a message that names you, arrives while you are in
    another window, the taskbar button lights up and gets a dot in your
    accent colour until you come back.
  - **An icon in the notification area**: click it to bring Comic Chat to
    the front, or right-click it for a menu that opens the program or any of
    its rooms, sets you away, turns sounds off, opens a new connection or
    disconnects, chooses whether minimizing hides the window there, and
    exits. Its tip names the room. A
    whisper, or a message that names you, puts a dot in your accent colour on
    it until you come back; while the window is hidden there, Windows shows
    a notification too, and clicking that opens the program. Turn the icon
    off, or turn on **Minimize to Notification Area**, from the View menu.
  - Closing Comic Chat while it is minimized no longer makes it open
    un-maximized the next time.
  - Snap layouts on the maximize button and dark title bars, as before.
  - Choosing a sound folder uses Windows' own folder picker instead of the
    old folder tree.
  - Settings that used to go into a file in the Windows folder are kept in
    your registry with the rest, and the desktop and Favorites folders are
    found the current way, so a moved or redirected folder is honoured.

### Networking and security

- **Reconnecting.** When the server or the network drops a connection, every
  client connects again after 2, 4, 8 … up to 120 seconds and rejoins every
  room that was open. An account's password is asked for again, because it
  is never kept. Disconnecting yourself, or a check that fails (a wrong
  certificate, a refused sign-in), does not reconnect.

- TLS 1.3 through ArmorTLS, preferring the post-quantum hybrid
  **X25519MLKEM768** key exchange and AES-256-GCM. The status bar says when a
  connection is post-quantum.
- Certificate verification, pinning and client certificates (CertFP); a
  server whose certificate cannot be checked can still be used, encrypted but
  clearly marked *TLS not verified*.
- Happy Eyeballs (IPv6 and IPv4 raced), TCP_NODELAY and keepalive tuning, and
  Multipath TCP on macOS.
- Faster network handling in the Qt, GTK and Mac clients: incoming lines are
  split a whole line at a time and parsed with far fewer allocations (about
  2.5 times the throughput overall), reads take up to 64 KB, and what the
  client sends in answer to one read (and, in the GTK and Mac apps, one tick
  or one message) leaves as one TLS batch and one socket write.
- Current default servers.
- IRCv3: capabilities, server-time, message tags, echo-message, replies,
  reactions, typing, edits and room history; SCRAM sign-in with two-factor
  codes; member prefixes and modes read from the server's 005.
- **Choose how to sign in** for each server in Options > Servers: SASL with
  the best method the server offers (SCRAM, then PLAIN), or a fixed SCRAM-
  SHA-512, SCRAM-SHA-256, PLAIN, EXTERNAL (client certificate) or Onyx
  session token; services sign-in after you connect with NickServ IDENTIFY,
  QuakeNet's Q AUTH, GameSurge's AuthServ AUTH or Undernet's X LOGIN; or a
  plain server password. Services sign-in waits up to eight seconds for the
  service to answer before joining rooms, so you enter them already signed
  in.
- The character art is unpacked by Zig's memory-safe inflate in ArmorTLS
  instead of a separately built zlib. It checks every stream's checksum and
  never writes past its buffer, so damaged or hostile `.avb` files are
  refused.
- Remembered passwords are sealed with Windows Data Protection (DPAPI), so
  only your Windows account can read them, and may be as long as 1024
  characters.

### /sysinfo

In the spirit of mIRC's moo.dll, **/sysinfo** says your system and client
statistics in the room: operating system, processor, memory, disk, graphics,
screen, network traffic since boot, uptime, and the client's network,
encryption, time connected, people and traffic.

- `/sysinfo os` (or `cpu`, `mem`, `disk`, `gpu`, `screen`, `net`, `uptime`,
  `client`) says one part; `/uptime` is `/sysinfo uptime`.
- `-l` shows the lines only to you. Outside a room, and in encrypted rooms,
  they are only shown to you.
- Nothing is sent unless you type the command, and the lines never include the
  computer's name, your user name, addresses, serial numbers or file paths.

### Flood protection

The same flood protection in every client (`clients/portable/floodguard.cpp`):

- People who flood are ignored for three minutes, by host: too many lines or
  too much text, repeated lines (colours, spacing and pose annotations don't
  hide a repeat), the same line from several people, CTCP requests (never
  answered), nick changes, and joining and leaving. While the room floods,
  people who just joined are held back. The status window says who and why.
- Your own lines are paced like the server's flood limit: a short burst, then
  about one line every two seconds. Protocol replies go at once.
- `/flood [on|off|list|clear]`, `/ignore [nick-or-mask [minutes]]` and
  `/unignore nick|mask|all`. In the Windows client, the Automation options
  page's flood setting turns it on and off and sets how many lines in how many
  seconds; its ignores are now timed, not permanent.
- **Flood Protection...** (View in the Windows client, Tools in the Qt, GTK
  and Mac clients) sets every limit and lists who is ignored.

### Scripting

See the [scripting guide](SCRIPTING.md).

- **mIRC scripts** (`.mrc`) run in every client with a built-in interpreter:
  aliases, remote events, `ctcp` and `raw` handlers, groups, `if`/`while`,
  global and local variables, timers, hash tables, ini and text files, user
  levels, `/signal`, `$regex` and more than 200 identifiers. Scripts cannot
  run programs, open sockets or load DLLs.
- mIRC **popup menus** (`menu nicklist`, `channel`, `status`, `menubar`)
  appear when you right-click a member or the conversation and under
  **Script Commands**.
- mIRC **file and binary commands** (`fopen`, `fwrite`, `bset`, `bread`,
  `/filter`, `/play`...), **hashes** (`$md5`, `$sha256`, `$crc`, `$hmac`...),
  the **notify list** over MONITOR or ISON, server details from `005`
  (`$isupport`, `$prefix`, `$chanmodes`...), IRCv3 tags (`$msgtags`), and
  `PING`, `USERMODE`, `SERVERMODE`, `NOTIFY` and `UNOTIFY` events.
- **Python, JavaScript, Java and Rust** scripts run as their own processes,
  with a small library for each language that the client writes into the
  scripts folder. Java and Rust scripts are compiled when they change.
- **Scripts...** (View in the Windows client, Tools in the others) lists the
  scripts and their status, makes, edits, reloads and removes them, and shows
  their output.
- What scripts send is paced by flood protection.

### IRC servers

UnrealIRCd 6, Solanum and InspIRCd 4 are supported: capability
negotiation, their `005` settings, ranks (`~&@%+`) with multi-prefix `NAMES`,
channel modes, extended bans, nickname changes, invites and their error
replies. CI builds each server and runs the shared IRC core against it.

### Onyx

Accounts, protected (end-to-end encrypted) rooms with device review, and room
voice and video calls with a device picker, in the Qt client and the x64
Windows client.

**Onyx calls replace NetMeeting** in `CChat.exe`. Room calls are now part of
the x64 client itself and no longer need the optional Qt bridge: choose
**Room > Onyx Room Call**, **Member > Start Onyx Call** (where NetMeeting's
call used to be, also on a member's right-click menu) or the camera button
on the member toolbar. The call window joins the room's call with your
microphone, or your microphone and camera; picks the microphone, speaker and
camera; mutes you; shows the room's video with your own picture in the
corner; and says how many others are in the call. It speaks the same Onyx
native media as the Qt client (Cadence voice and video in authenticated
UDP frames), so both clients can be in one call. Calls are offered only in
a joined Onyx room whose verified policy permits them, on a verified TLS
connection with a signed-in account, and the window says plainly that call
media is not encrypted. The camera uses Media Foundation where Windows has
it; voice calls work without it.

### Repository layout

The clients now live together under `clients/`: `clients/windows` (was
`v2.5-beta-1-modern`), `clients/portable` (was `portable-client`) and
`clients/classic` (was `v1.0-pre-modern`). Microsoft's original headers,
libraries and companion material are in `original/` (was `artifacts`), and
the two modernized companion files moved into `clients/windows/core`.

## Removed

- The untouched source snapshots of Comic Chat 1.0 pre-release, 1.0, 2.1 beta
  and 2.5 beta 1, and the `file dates.txt` listing. Nothing built from them; the
  original art the remasters come from moved to
  `clients/windows/assets/original/`. The snapshots remain in this
  repository's git history and in Microsoft's
  [microsoft/comic-chat](https://github.com/microsoft/comic-chat).
- **Cascade, Tile Horizontally, Tile Vertically, Auto Tile and Arrange
  Icons** from the Windows client's Window menu: rooms are tabs, or windows of
  their own.
- **Macros.** The Member > Macros menu, Define Macro dialog and the Alt+0 to
  Alt+9 keys of the Windows client. Scripts do all of that; saved macros are
  converted into `macros.mrc` the first time the client starts, and automation
  rules that ran a macro run its alias.
- **NetMeeting**, entirely, from the Windows client: the Member menu item,
  toolbar button and option, calls to and from other members (the NETMEET
  request is no longer answered), the NetMeeting-hosted chat mode and its
  menus, toolbars and pages, the conferencing headers and its automation
  command. NetMeeting is gone from Windows; Onyx room calls take its place
  (see Onyx).
- **Content Advisor**, entirely: the ratings option and its checks before
  listing rooms, entering one, receiving files or invitations, or fetching
  characters and backgrounds. MSRATING.DLL is gone from Windows.
- **Microsoft on the Web** and the WinHelp help file: the Windows client no
  longer ships `cchat.hlp`. Its new HTML help takes its place (see Look and
  feel), and the Help menu's scripting guide, release notes and problem
  reports go to this project on GitHub.
- **The 32-bit (x86) build of `CChat.exe`.** The Windows client is 64-bit
  only, so every copy has TLS, account sign-in and Onyx. The classic 1.0
  client is still a 32-bit program.
- The 1998 anti-piracy warning in the About boxes, which no longer applies to
  MIT-licensed code; the dedication takes its place.

## Known limitations

- Builds are unsigned until signing certificates are configured, so Windows
  SmartScreen and macOS Gatekeeper may ask you to confirm the first launch.
  The build workflows sign with Authenticode, and with a Developer ID and
  notarization, as soon as those certificates are added as repository
  secrets (`WINDOWS_SIGNING_PFX`, `WINDOWS_SIGNING_PASSWORD`;
  `MACOS_SIGNING_P12`, `MACOS_SIGNING_PASSWORD`, `MACOS_SIGNING_IDENTITY`,
  and for notarization `APPLE_ID`, `APPLE_TEAM_ID`, `APPLE_APP_PASSWORD`).
- The Mac app does not have protected (end-to-end encrypted) rooms, message
  actions or the client certificate and pinning options; the Qt and GTK
  clients do. In the GTK app protected rooms need password sign-in (not a
  client certificate), and session tokens (SESSION-TOKEN) and resuming a
  session are Qt only.
- See each client's README for its remaining differences from the original.
