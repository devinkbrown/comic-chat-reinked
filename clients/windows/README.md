# Comic Chat: Reinked for Windows (`clients/windows`)

*Comic Chat: Reinked 3.0 is dedicated, with thanks, to all of the former MSN
staff, and especially to Koach and Stormy. The dedication is in this client's
**Help > About** box.*

This folder is the Windows client of Comic Chat: Reinked: a **modernized port
of Microsoft Chat 2.5 beta-1**, the June 1998 client and the most advanced
version Microsoft released the source of. It builds with current Visual Studio
for x86 and x64 and reports itself as *Comic Chat: Reinked 3.0* in its About
box, file properties and CTCP VERSION reply (`chatver.h`).

The untouched 2.5 beta-1 source is no longer kept beside it; it is in this
repository's git history and in Microsoft's
[microsoft/comic-chat](https://github.com/microsoft/comic-chat). The original
characters, backdrops and resources it shipped with are kept in
[`assets/original/`](assets/original), and the remastered art built from them
in [`assets/remastered/`](assets/remastered).

The original 2.5 source built with the **Windows NT DDK `BUILD.EXE`** system
(`sources` / `dirs` / `makefile.def`). This folder replaces that with a clean,
self-contained **`nmake` makefile** (`chat.mak`) that uses a modern Visual Studio
C++/MFC toolchain in MSVC's `/std:c++latest` mode.

## Building

### Meson and Ninja

Open a Visual Studio 2022 x86 or x64 developer prompt with the Windows SDK,
MFC and its Spectre-mitigated libraries installed. Install Python, Meson 1.8+
and Ninja. Run these commands from the repository root for Win32.

```bat
meson setup build-mfc-x86 clients/windows --buildtype=release
meson compile -C build-mfc-x86
meson test -C build-mfc-x86 --print-errorlogs
```

Use a separate build directory from an x64 developer prompt for ArmorTLS.
Pass the x64 static zlib archive and Zig 0.17.0 executable.

```bat
meson setup build-mfc-x64 clients\windows --buildtype=release "-Dzlib_lib=C:\deps\zlib\libzs.lib" "-Darmor_zig=C:\deps\zig\zig.exe"
meson compile -C build-mfc-x64
meson test -C build-mfc-x64 --print-errorlogs
meson install -C build-mfc-x64 --destdir "%CD%\stage"
```

The installed `bin` directory contains `CChat.exe`, its MIDL type library,
the original Help file, `ComicArt` and `ArtPack1`. The executable uses static
MFC and CRT libraries.
The tests exercise the original IRC send queue and DCC on loopback. The x64
suite also checks the TLS handshake, SASL credentials and room policy. Pass
`-Donyx_server=C:\path\to\onyx-server.exe` to run the live account fixture
against the pinned daemon and, with `onyx_ui=protected`, the device trust,
encrypted text and revocation scenarios. For Debug,
select `--buildtype=debug` and supply a matching debug static zlib on x64.

The base client uses MFC for its user interface. Onyx room calls (voice and
video, **Room > Onyx Room Call**) are part of the base x64 client, in its own
call window; the Qt bridge below is needed only for device review and
protected rooms.
To enable the x64 Onyx device dialog, put the MSVC Qt 6 SDK's `bin` directory
on `PATH` and add `-Donyx_ui=device` at setup. Use `-Donyx_ui=protected` for
the protected-text workspace. Both modes compile the bridge DLL from source.

`meson install` stages a developer installation. To assemble a redistributable
protected Release package, run the matching Qt SDK's deployment tool on the
staged DLL and keep the generated runtime libraries and platform plugins.

```bat
windeployqt --release "%CD%\stage\bin\classic_onyx_review.dll"
```

Include the corresponding build sources for the native client, Qt bridge and
ArmorTLS adapter, the original project and Onyx license texts, and the license
materials for the deployed Qt libraries, zlib and Zig toolchain. Place these
beside the runtime files in the release archive. The protected-package smoke
test opens a saved conversation on a private desktop and checks that the
original client loads the packaged DLLs.

### NMake

Install Visual Studio with C++ and static MFC support. For the original Win32
target, use an x86 Visual Studio developer prompt:

```bat
call "<VisualStudio>\VC\Auxiliary\Build\vcvars32.bat"
cd clients/windows
nmake /f chat.mak CFG="chat - Win32 Release"    REM optimized, for everyday use
nmake /f chat.mak CFG="chat - Win32 Debug"      REM asserts + TRACE for DebugView
```

Two configurations are provided:

- **Release** -> `Release\CChat.exe` (optimized `/MT`/`/O2`, `NDEBUG`). Use this
  for normal use. It behaves like the original shipped product.
- **Debug** -> `Debug\CChat.exe` (`/MTd`/`/Od`, `_DEBUG`). Use this for
  development: it emits `TRACE` output (viewable in Sysinternals **DebugView**)
  and keeps assertions, which is handy when investigating behavior.

Both link MFC statically. Character/backdrop art lives next to the source in
[`comicart\`](comicart) as `.avb` / `.bgb` files.

The x64 configurations require the x64 Visual Studio developer environment,
Python 3, Zig 0.17.0 and an x64 static zlib. Pass the zlib archive with
`ZLIB_LIB`. The makefile builds the vendored x64 ArmorTLS adapter and links it
with the Windows certificate and system libraries. The Win32 targets use the
historical x86 zlib and require no Zig installation.

```bat
call "<VisualStudio>\VC\Auxiliary\Build\vcvars64.bat"
nmake /f chat.mak "CFG=chat - x64 Release" "ZLIB_LIB=C:\path\to\libzs.lib" "ARMOR_ZIG=C:\path\to\zig.exe"
```

The C++ targets use `/std:c++latest`. Available C++26 language and library features
depend on the installed Visual Studio toolset.

> **Why two configs?** This is a 1996-1998 MFC app. A modern *debug* build injects
> assertions (debug-heap validation, MFC teardown-order and CRT range checks)
> that did **not** exist in its original MFC 4.0 / old-CRT toolchain. Several of
> them fire harmlessly during normal use and shutdown; left as modal dialogs they
> can block `CWinApp::ExitInstance` (where settings are saved), which can make
> settings appear not to persist. The **Release** build has none of these and
> runs/saves exactly like the original. The Debug build additionally installs a
> CRT report hook to suppress those assertion dialogs and saves settings at frame
> close, so it stays usable too.

> The makefile does **not** track header dependencies. After editing any `.h`,
> delete the matching `Debug\*.obj` / `Release\*.obj` and rebuild so the change
> propagates everywhere.

## What changed to build under a modern compiler

### Build system
- New **`chat.mak`** (replaces the NT DDK `sources`/`dirs` build). Precompiled
  headers are intentionally disabled for robustness.
- Compiler switches that restore legacy behaviour:
  `/std:c++latest`, `/Zc:forScope-` (old for-loop scoping), `/Zc:strictStrings-`
  (string-literal → `char*`), plus `/FORCE:MULTIPLE /nodefaultlib:"libc"` and the
  spectre-mitigated ATLMFC lib path.
- The x64 target builds a static ArmorTLS library with Python 3 and Zig 0.17.0
  and links it with the Windows `crypt32`, `advapi32` and `ntdll` libraries.
  Win32 builds use plaintext IRC and the original x86 zlib. See
  [`../../armortls/README.md`](../../armortls/README.md) for source and licensing details.
- `MIDL` generates `icchat.h` / `icchat_i.c` from `base\icchat.idl`.
- The delay-load DLL wrapper (`dlylddll.c`) is compiled in; it provides the
  `wininet` thunks. `wininet.lib` is linked.

### Legacy C++ fixes
- Removed trailing `inline` on declarations/definitions (`f() inline;`/`{`).
- Added missing return types (e.g. several `splinutl` functions, `SortFunc`,
  `GetIndex`).
- Renamed `DECLARE_OLECMD_MAP` / `GetCommandMap` → `MY_*` / `MyGetCommandMap`
  to avoid a covariant-return clash with modern `CCmdTarget::GetCommandMap`.
- Cast `const`-qualified `strchr`/`strstr` results back to `char*`.
- Renamed `avbfile` / `avatar` `INT8/INT16/INT32` → `AVBINT8/16/32` (they
  collided with the SDK's signed `INT8/16/32`).
- `mcithrd`: local `MSG` for the thread pump, 3-arg `PostThreadMessage`.
- `chatsrv::ReattachTo` now uses `CAsyncSocket::Detach/AttachHandle` (the modern
  MFC socket handle map is internal).
- Misc: `CWnd::CreateEx` qualification, `abs` → `labs((long))`, `const int`s in
  `ColorDlg.h`.

### Two fixes that were the real blockers
- **`stdafx.h`**: removed the 1998 `#define tagLVITEMA _LV_ITEMA` (and
  `LVFINDINFO`/`TCITEM`) remap. It was added to match MFC 4.0's old common-control
  struct tags; modern MFC and the SDK both use the new tags, so the remap instead
  *broke* linking against `CListCtrl`/`CTabCtrl`.
- **`stdafx.cpp`**: added a **Common Controls v6 manifest dependency**. The 2.5
  toolbar is a rebar (`CCoolBar`), and `RB_INSERTBAND` fails unless the loaded
  `comctl32` matches the modern `REBARBANDINFO` size. Without this the toolbar
  fails to create → the main frame fails → a debug-heap assertion on cleanup.
  This is the manifest that makes the app actually start.

### Other build-enabling changes
- `resource.h`: shifted the 9 `ID_EM_*` emotion IDs out of MFC's reserved
  `0xF006` string-table range (they collided with `afxres.rc`).
- Added **`chatver.h`** and **`chatver.rc`** (the version stamp; these were
  generated by the original DDK build and were missing from the source drop).
- Shared fix in [`../../original/core/urlutil.cpp`](../../original/core/urlutil.cpp)
  (`const int` + `(LPTSTR)` casts).

## Display scaling

The Win32 and x64 executables embed a PerMonitorV2 manifest. On supported Windows
versions the main window follows the monitor DPI and resizes its toolbars, tabs,
member portraits, and expression wheel. Windows scales each dialog on its monitor.
Member portraits use each character's neutral face from the remastered color art,
cropped to the drawing and filtered down to the list size for smooth edges.
Characters without color faces keep their original list icon.
The comic page and its backing bitmap use the same TWIP-to-pixel mapping, and
printing uses the printer's own resolution. The implementation and private-desktop
regression test are described in [DPI awareness](../../docs/dpi-awareness.md)

## Other modernization fixes

- **Mouse-wheel scrolling** in the comic view (`CPageView::OnMouseWheel`).
- **Panels-per-row auto-fit** on resize — `CPageView` chooses the largest
  comfortable column count for the current width, deferred via a posted
  `WM_AUTOFITPANELS` message to avoid `WM_SIZE` re-entrancy.
- **IRC JOIN parsing** — modern servers (e.g. Libera) send `JOIN #channel` with
  the channel as a normal argument rather than a `:`-trailing parameter; the JOIN
  handler now recovers the channel from `args[1]` so rooms register correctly.
- **Text view buffer tracking** — modern RichEdit stores a line break as a single
  `\r`, so the old `m_dwBuffSize` accounting (which counted `\r\n` as two) drifted
  and tripped debug assertions; it now resyncs to the control's actual length.
- **No dead-server downloads** — Comic Chat used to fetch custom characters and
  backdrops from Microsoft's (now-gone) art servers. Both download paths are
  disabled in favor of the bundled art, with a one-time heads-up dialog.
- **Bundled-art lookup** — the art is found whether it sits next to the exe
  (distribution) or one directory up (the dev `Debug\` layout).
- **On-screen startup window** — a stale/oversized saved placement is shrunk to
  the work area and clamped fully on-screen.
- **Safe `is*` functions** ([`safectype.h`](safectype.h)) — `isspace`/`isdigit`/
  etc. are wrapped to pass `unsigned char`, so high-byte characters no longer trip
  the modern debug CRT.
- **Default comic balloon font** bumped from 9pt to 12pt for readability on large
  high-DPI panels (`IDS_DFLT_COMICSPNTSIZE`).
- **Hardened artwork decoding** ([`asset_limits.h`](asset_limits.h)) — the AVB,
  BGB and BMP readers check dimensions, planes, bit depth, compression, palette
  counts, bitmap offsets and the decoded size (64 MiB at most) before they
  allocate or call GDI. A compressed block must be present in the file before it
  is read, and its inflated size must match. The RLE4 and RLE8 expanders are
  bounds-checked. `tests\avb-render.cpp --hostile` feeds 27 crafted files and
  blocks to the decoders, and `--corpus` loads every shipped character, backdrop
  and pose (44 files, 745 poses). `tests\test-avatar-art.ps1` runs both.
- **Art downloads accept only `http://` and `https://` URLs**, so a character or
  backdrop reference cannot make WinINet open a local file or another scheme.
- **Current default servers** — the Microsoft and MSN chat servers no longer
  exist. On first run the client removes those entries and adds **Eshmaki**
  (`eshmaki.me`, TLS on 6697) and **Koach** (`irc.koach.com`, port 6667) at the
  top of the server list; servers you added yourself are kept.
- **Multi-server Connect page** — **Connect** lists your saved servers by network,
  address and security. **Add…** and **Edit…** open a small dialog for the network
  name, address, port, TLS and Onyx; **Remove** deletes an entry after asking.
  Double-click a server to connect. Sign-in details stay in
  **View > Options > Servers**.
- **Chat bubble styles** — **View > Theme > Customize...** has a **Chat bubbles** choice:
  Classic (the original Woodring balloons), Rounded, Square, or Soft (outlined
  and tinted with the theme's accent colour). High-contrast mode always uses
  Classic.

## Flood protection

Every line from the server goes through the flood guard shared with the other
clients (`../portable/floodguard.cpp`) before it reaches a room. People
who flood with lines, repeated text, CTCP requests, nick changes or joining and
leaving are ignored by host for three minutes, and the status window says so;
their CTCP requests are not answered. The Automation options page's "ignore
flooders" setting turns it on and off and sets how many lines in how many
seconds; the old permanent automatic ignore is gone.

What you type is paced like the server's flood limit, a short burst and then
about a line every two seconds, so a paste never gets you disconnected.
Encrypted Onyx rooms are not paced.

**/flood** [on | off | list | clear], **/ignore** [nick or mask [minutes]] and
**/unignore** nick, mask or all work as in the other clients.

**View > Flood Protection...** (also on the Automation page) sets every limit
and lists who is ignored. The settings are saved in the registry value `Flood`
and kept in step with the Automation page's own setting.

## Scripting

`mfcscript.cpp` runs the shared scripting core (`../portable/scripting.cpp`
and `msl.cpp`): mIRC scripts, and Python, JavaScript, Java and Rust scripts as
their own processes, from `%APPDATA%\Comic Chat\Scripts`. Server lines reach
scripts after flood protection; typed lines go to them before they are sent.
What scripts say to the open room appears in the comic. **View > Scripts...**
(also on the Automation page) manages them. See
[../../docs/SCRIPTING.md](../../docs/SCRIPTING.md)

The macros of the original (Member > Macros, Define Macro, Alt+0 to Alt+9 and
Ctrl+M) are gone. The first start converts saved macros into `macros.mrc`, one
alias each, and sets the registry value `MacrosConverted`; automation rules
that ran a macro now run its alias.

## System information: /sysinfo

Like mIRC's moo.dll, **/sysinfo** says your system and client statistics in the
room: Windows version and architecture, processor, cores, clock and load,
memory, free space on the system disk, graphics, screen, network traffic since
boot, uptime, and the client's network, encryption, time connected and people
in the room. **/sysinfo os** (or **cpu**, **mem**, **disk**, **gpu**,
**screen**, **net**, **uptime**, **client**) says one part, and **/uptime** is
**/sysinfo uptime**. Add **-l** to show the lines only in the status window.
Outside a room the lines are only shown to you.

The code is shared with the other clients (`../portable/sysinfo.cpp`).
Nothing is sent unless you type the command, and the lines never include the
computer's name, your user name, addresses, serial numbers or file paths.

## Plain-text view

**View > Plain Text** shows the room as a formatted transcript, and **View > Comic Strip** returns to the panels. The plain-text view now also has:

- **Timestamps.** Each new line (a speaker's header, an action, a join or departure, or an information line) starts with the local time as `[HH:MM]`. The text of a message under its header is not stamped. Right-click and choose **Show Timestamps** to turn them off or on. The setting is saved with the other text options.
- **Find.** Ctrl+Shift+F or **Find...** on the right-click menu opens the standard Find dialog, with Match case, Match whole word and direction. F3 finds the next match and Shift+F3 the previous one, wrapping once at the ends. Ctrl+F stays the composer's fixed-pitch shortcut.
- **Save Transcript.** Saves the transcript as plain text or rich text from the right-click menu. **File > Save As** with an `.rtf` name still works.
- A right-click menu with Copy, Select All, Find, Find Next, Find Previous, Show Timestamps, Save Transcript, Clear History, the two views and Room Properties.

## Signing in to an IRC or Onyx account

In the x64 client, open **View > Options > Servers**, select the server, and choose
**Account password (SASL)** or **Onyx session token (SASL)** under **Sign in using**.
Enter your account name in **Username**. Connect to the server's TLS port, normally
6697. After certificate verification, the client prompts for the password or issued
Onyx session token in a masked field. A password is sent with SCRAM-SHA-512 or
SCRAM-SHA-256 when the server offers it, so it never crosses the connection, and
the client checks the server's signature. Otherwise the client falls back to
PLAIN. For an Onyx account with two-factor authentication, the client then asks
for the authenticator code, identifies with `IDENTIFY`, and opens rooms only
after the server confirms it. The saved profile retains the account name and
sign-in method. Each new connection requests the credential again.

**Client certificate (SASL EXTERNAL)** signs in with a TLS client certificate
instead of a password. Set the certificate under **Certificate** in the same
server properties: a PEM file with the certificate and its unencrypted Ed25519,
ECDSA P-256 or RSA key. The ... button opens a file browser. The client reads the
file at each connection and sends the certificate when the server requests one,
so services that recognize its SHA-256 fingerprint (CertFP) also work with the
other sign-in methods.

The client waits for the server to confirm the requested account, SASL success, and
IRC registration before opening rooms. A refused login, account mismatch, logout,
or registration timeout closes the connection. To change accounts, disconnect and
reconnect using the other account. The Win32 build requires the x64 client for
these sign-in methods.

To exercise the native registration path, run the following in an x64 Visual Studio
developer PowerShell. The tests open the built executable's real credential dialogs
on private desktops and check masking and cancellation. The optional Onyx executable
exercises password and session-token logins, password rejection, and account
changes against a disposable localhost daemon. A second IRC user sends the same
notice text as the server to verify the client accepts account changes only from
the server.

```powershell
.\tests\test-classic-network.ps1 -TestName irc-armor -ZlibLibrary C:\path\to\libzs.lib -Zig C:\path\to\zig.exe -OnyxServer C:\path\to\onyx-server.exe
```

## Onyx room calls

x64 builds with the Onyx bridge (`-Donyx_ui=device` or `protected`, or NMake with
`ONYX_REVIEW_LIB`) add **Room call...** to the Room and Member menus when the bridge
was built with Qt Multimedia 6.4 or newer. It opens the same call window as the
portable client, on the client's verified connection. The window lists the
available microphones, speakers and cameras, starting on the system defaults. The
lists update when devices change and lock while the call is live. Choose **Join with
microphone** or **Join with microphone and camera**; **Leave call** or closing the
window stops capture.

Calls need a signed-in account over verified TLS and a joined room whose verified
policy permits plaintext. Native UDP media carries **unencrypted audio and video**,
and the window says so before joining. Rooms that require end-to-end encryption
refuse calls. Leaving the room, disconnecting, a nickname or account change, or a
policy change ends the call. The client writes only the call's own `MEDIA` commands
for that room and its `PING` barrier.

`live-native-group.py --native-call` (or `test-classic-network.ps1 -TestName native-group -TestNativeCall`)
runs two original clients against a disposable Onyx daemon with native media. It
checks the room and policy permission, the device lists, real offer/answer
signaling through the original socket, delivery of the native endpoint and media
key, and that leaving the room closes the call. The fixture withholds the media key
from the dialog so it never opens a microphone, speaker or camera. Device capture
and playback are covered by the portable client's tests, which use the same
dialog code.

## Checking 32-bit and 64-bit Windows behavior

Run `tests\test-classic-network.ps1 -TestName native-width` from each architecture's
Visual Studio developer shell, using the same library paths as its release build.
The test opens a font dialog on a private desktop, plays a silent WAV through the
Windows MCI driver, and checks tooltip and member-list identity. It also checks
notification ordering, round-trips an original 32-bit notification record, and
loads a fixture DLL at a fixed address to verify the optional module wrappers.
It checks CTCP PING timestamps beyond 2038 and compares generated IRC MODE and
PING messages with their expected wire text.

## DCC file transfers

The Windows x86 and x64 clients accept active IPv4 DCC SEND offers from 1 to
9,223,372,036,854,775,807 bytes. An omitted size is also accepted and the
receiver reads until orderly socket close. The source and destination
filesystems, available space and peer software can impose smaller limits.
Classic peers with signed 32-bit file sizes are limited to 2,147,483,647 bytes.

The offer carries a decimal byte count. Each acknowledgment carries the low
32 bits of the cumulative byte count in four network-order bytes. The sender
waits for each 8 KiB block to be acknowledged before sending another, including
at the 4 GiB rollover. Receives write to a sibling file and replace the chosen
destination only after the transfer and disk flush succeed. DCC uses a separate
direct TCP connection and transfers its contents in plaintext.

Run the full boundary test from an x86 or x64 Visual Studio developer shell
with the same library paths as the corresponding Release build.

~~~powershell
.\tests\test-classic-network.ps1 -TestName dcc-loopback -LargeDcc
~~~

The full test requires a sparse-file-capable Windows temporary volume and
at least 5 GiB free. Its independent socket peers send and receive 4,294,967,553
bytes, checking the four-byte acknowledgments and comparing every file byte.
The default PowerShell test checks small transfers, short receives, size limits,
rollover arithmetic and the progress dialog without writing a multi-gigabyte file.

## Known differences / not yet ported

- **Onyx room policies.** The original client detects advertised Onyx capabilities. Select **Onyx room policy** in the saved server properties to require verified TLS and policy checks even when a server hides its capabilities. Each joined room remains read-only until its server confirms that plaintext is allowed. Required encryption and unconfirmed policies lock room messaging and comic actions. A policy change invalidates the previous reply. The standard build displays a locked placeholder for protected traffic.
- **Classic IRC transport.** In server properties, **Require TLS** selects the
  certificate-verified ArmorTLS 1.3 transport. New server entries default to
  TLS on port 6697. Saved profiles from older releases keep their port and
  plaintext mode. A network containing TLS endpoints uses those endpoints for
  automatic connections. A failed handshake ends the secure connection.
  Upstream ArmorTLS requires a 64-bit process. The Win32 executable can use
  explicit plaintext profiles and refuses TLS-required profiles before IRC
  registration. Run `tests/test-classic-armor.ps1` from an x64 Visual Studio
  developer shell to exercise the native MFC transport independently.
  **Accept invalid certificates** connects to a server whose certificate is
  self-signed, expired, for another name or from an unknown CA, after a warning.
  The connection is encrypted but not verified. The status bar shows the
  server's SHA-256 fingerprint so it can be compared with the operator's. The
  option is unavailable with **Onyx room policy** and with SASL sign-in, and an
  unverified connection never counts as verified TLS for account, room-policy,
  device-review or call features.
  For a server that uses its own certificate instead of one from a public CA,
  enter the certificate's SHA-256 fingerprint under **Fingerprint**. The client
  then accepts only that certificate, whatever its issuer, name or dates, and
  treats the connection as verified, so SASL and Onyx features stay available.
  A different certificate closes the connection and shows its fingerprint.
- **Balloon word-wrap** is intentionally left as-is: 2.5 already has a more
  advanced international, word-boundary-aware wrapper
  (`FindSubStringForINTLThatFits`), so the simpler `clients/classic` fix is not
  needed here.


## Testing protected Onyx rooms in the original x64 client

The optional x64 acceptance build adds **Verify Onyx devices** and **Protected Onyx room**
commands to the room menu. Its private text editor and transcript run in the
original MFC process and use its authenticated ArmorTLS socket. The original
comic document and print view receive a locked placeholder. The Win32 and
standard x64 builds keep required-room composition locked.

Build the shared Qt 6 bridge and test driver with CMake targets
`classic_onyx_review` and `classic_review_widget_test` in the portable client's
x64 Release build. From an x64 Visual Studio developer PowerShell, put that
build and the matching Qt runtime on PATH, set QT_PLUGIN_PATH to the Qt plugins
directory, and run the following with the pinned Onyx daemon and x64 libraries.

```powershell
.\tests\test-classic-network.ps1 -TestName native-group `
  -BuildDirectory work\protected-acceptance `
  -ArmorLibrary $armor -ZlibLibrary $zlib `
  -ReviewLibrary $bridge -ReviewWidgetTestLibrary $widgets -OnyxServer $daemon
```

The fixture starts two original-client sockets on private Windows desktops,
enrolls disposable devices, verifies their fingerprints and compares a signed
checkpoint. It exercises encrypted operator backups, message exchange, device
retirement and revocation during a blocked socket write. This prototype covers
live protected text. Private comic rendering, history retrieval, backup import
and protected media remain outstanding in the original client.

### Two-speaker panel (acceptance build)

With `-TestNativePairView` (which implies `-TestNativePairBinding`), the
protected room's Conversation tab shows the latest two distinct speakers in one
320 × 276 establishing shot above the transcript. The original layout places
both installed characters, and the original Woodring balloons route their
speech. The panel draws only an authenticated two-speaker revision. It is inert
and uncopyable, and it is cleared on downgrade, disconnect, part, device
retirement and loss of capability or ownership. The fixture checks that the
product panel matches, pixel for pixel, the joint frame the independent
archived-renderer comparison verified. It also checks that a repeated draw holds
no further GDI objects. The nmake switch is `NATIVE_PAIR_VIEW_ACCEPTANCE=1`; the
bridge needs the CMake option `COMIC_CHAT_NATIVE_PAIR_VIEW=ON`. Standard builds
do not include the panel.
