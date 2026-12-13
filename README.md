# Comic Chat: Reinked

**Comic Chat: Reinked 3.0** is an unofficial, community-maintained continuation
of Microsoft Comic Chat, the 1996 IRC client that turns a conversation into a
comic strip as it happens. Reinked keeps the original comic engine and
characters, redraws the art, and brings the client to today's systems and
networks: Windows, macOS, Linux and FreeBSD, TLS 1.3 with post-quantum key
exchange, and modern IRC.

It is not affiliated with, endorsed by or supported by Microsoft. Microsoft
released the original Comic Chat source under the MIT license.

![Comic Chat](clients/windows/readme.gif)

## Dedication

This release is dedicated, with thanks, to all of the former MSN staff, and
especially to **Koach** and **Stormy**. The dedication appears in the About box
of every Comic Chat: Reinked client.

## Contents

- [The clients](#the-clients)
- [What's new in 3.0](#whats-new-in-30)
- [How Comic Chat works](#how-comic-chat-works)
- [Download](#download)
- [Servers](#servers)
- [Building](#building)
- [Repository layout](#repository-layout)
- [Documentation](#documentation)
- [History](#history)
- [License](#license)
- [Contributing](#contributing)
- [Trademarks](#trademarks)

## The clients

All of them speak the same wire format, so a room can mix them freely, along
with ordinary text-only IRC clients.

| Client | Platforms | Source | Notes |
|---|---|---|---|
| **Comic Chat: Reinked** (`CChat.exe`) | Windows x64 | [`clients/windows/`](clients/windows/) | The original 2.5 MFC client, modernized, with verified TLS 1.3, IRCv3, Onyx accounts, protected rooms, room calls and built-in help. |
| **Comic Chat Qt** (`comic-chat-portable`) | Windows, macOS, Linux, FreeBSD | [`clients/portable/`](clients/portable/) | Qt 6 client with the original comic engine and art formats, Onyx accounts, protected rooms and voice and video calls. |
| **Comic Chat.app** | macOS | [`clients/portable/native/macos/`](clients/portable/native/macos/) | Native AppKit app: sidebar, comic page, inspector with the people in the room, your character and the emotion wheel; Network.framework networking. |
| **comic-chat-gtk** | Linux, FreeBSD | [`clients/portable/native/gtk/`](clients/portable/native/gtk/) | Native GTK 4 app with the original layout. |
| **Comic Chat 1.0 classic** | Windows x86 | [`clients/classic/`](clients/classic/) | The 1996 client, building with today's Visual Studio, DPI-aware. Kept for those who want the first version. |

The Mac and GTK apps share one core with the Qt client: the IRC session
(`clients/portable/native/irc_session.cpp`) and an off-screen comic engine
(`clients/portable/native/comic_engine.cpp`) that runs the same page, balloon and
pose code.

## What's new in 3.0

The full list is in the [3.0 release notes](docs/RELEASE-NOTES.md). In short:

- **Every platform.** Windows (64-bit), macOS (native AppKit and Qt), Linux and FreeBSD (GTK 4 and Qt).
- **Remastered art.** Colour remasters of the characters, backdrops, toolbar glyphs, emotion wheel and member-list heads, with the 1996 art still loadable.
- **Secure by default.** TLS 1.3 through ArmorTLS, preferring the post-quantum hybrid X25519MLKEM768 key exchange and AES-256-GCM; certificate verification, pinning and client certificates; SCRAM sign-in with two-factor codes.
- **Modern IRC.** IRCv3 capabilities, server-time, message tags, echo-message, replies, reactions, typing, edits and room history; one connection per server, titled *Network - Room*; current default servers.
- **Faster connections.** Happy Eyeballs (IPv6 and IPv4 raced), TCP_NODELAY and keepalive, and Multipath TCP on macOS.
- **Your comic, your way.** Light and dark themes, four balloon styles (Classic, Rounded, Square, Soft), and **Panels per Row**: automatic, or 1 to 6 panels across, with Small, Classic or Large panels.
- **Onyx.** Accounts, protected (end-to-end encrypted) rooms, device review and room voice and video calls.
- **`/sysinfo`.** Share your system and client statistics in a room, like mIRC's moo.dll. See [below](#sysinfo).
- **Flood protection.** People who flood the room are ignored for a few minutes, and what you send is paced so the server never drops you for flooding. A Flood Protection dialog sets every limit. See [below](#flood-protection).
- **Scripting.** mIRC scripts run in every client, and Python, JavaScript, Java and Rust scripts run alongside it, managed from a Scripts dialog. They replace the old macros. See [below](#scripting).
- **UnrealIRCd, Solanum and InspIRCd.** Their ranks, channel modes and extended bans are understood, and CI tests the shared IRC core against all three.
- **Older code removed.** The untouched 1996–1998 source snapshots are gone from the tree; see [History](#history).

### /sysinfo

Type **/sysinfo** in a room to say your operating system, processor, memory,
disk, graphics, screen, network traffic, uptime and client statistics.
**/sysinfo cpu** (or `os`, `mem`, `disk`, `gpu`, `screen`, `net`, `uptime`,
`client`) says one part, **/uptime** is short for `/sysinfo uptime`, and **-l**
shows the lines only to you. Nothing is sent unless you type the command, and it
never includes the computer's name, your user name, addresses or serial numbers.

### Flood protection

Every client watches for flooding and quietly ignores the flooder for three
minutes, by host, so their other nicknames are ignored too: too many lines or
too much text, the same line over and over (colours and poses don't hide it),
the same line from several people at once, CTCP requests (capped per person
and overall, then left unanswered), nick changes, and joining and leaving. While the whole room is
flooded, people who joined in the last minute are held back. A line in the
status window says who was ignored and why.

What you send is paced the way servers count it: a short burst goes at once,
then about one line every two seconds, so a long paste never gets you
disconnected for excess flood.

- **/flood** shows the settings; **/flood off** and **/flood on** turn it off
  and on (remembered); **/flood list** shows who is ignored; **/flood clear**
  lifts every ignore.
- **/ignore nick** (or a mask such as `*!*@host`) **[minutes]** ignores someone
  yourself; with no minutes, until you **/unignore** them. **/ignore** alone lists them.
- **/unignore nick**, a mask, or **all** lets them back.

**Flood Protection...** (View in the Windows client, Tools in the others) sets
each limit: lines, text, repeats, spam, CTCP, nick changes, joins and leaves,
the whole room, how long people are ignored, and the pacing of what you send.
It also lists who is ignored, so you can let them back.

### Scripting

Every client runs **mIRC scripts** (`.mrc`) with its own interpreter:
aliases, `on TEXT`/`JOIN`/... events, `ctcp` and `raw` handlers, groups,
variables, timers, hash tables, ini files and a long list of identifiers.
**Python**, **JavaScript**, **Java** and **Rust** scripts run as their own
processes with the language you have installed, using a small library the
client provides. **Scripts...** (View in the Windows client, Tools in the
others) lists them, makes new ones, edits, reloads and turns them off and on.
The [scripting guide](docs/SCRIPTING.md) has the details.

Scripts replace the **macros** of Comic Chat 1996 to 2.5 (Alt+0 to Alt+9 canned
lines). The Windows client turns your saved macros into `macros.mrc` the first
time it starts.

## How Comic Chat works

As people type, each Comic Chat client decides, on its own:

- which characters appear in each panel, and where they stand and face;
- their gestures and facial expressions, from the words and the emotion wheel;
- the balloon's shape, outline and layout (say, think, whisper or action);
- when to start a new panel, and how far to zoom.

Every client draws the strip itself from the plain IRC text, so people using
ordinary IRC clients appear as characters too.

## Download

- **Comic Chat: Reinked 3.0** builds are on this repository's
  [Releases](https://github.com/devinkbrown/comic-chat-reinked/releases) page.
  Every file is built and tested by GitHub Actions from the tagged commit and
  listed in the release's `SHA256SUMS.txt`. Windows ZIPs are portable: extract
  the whole folder and run `CChat.exe`. On a Mac, open the DMG and drag
  `Comic Chat.app` to Applications.
- **The original Microsoft Comic Chat 2.5** is available from
  [Mermaid Elizabeth's Microsoft Chat Resources](https://mermeliz.com/).
- **Microsoft's own unofficial modern builds** of 1.0 and 2.5 beta 1 are in the
  [microsoft/comic-chat releases](https://github.com/microsoft/comic-chat/releases/tag/unofficial-modern-builds-2026-07).

Builds are unsigned. Windows SmartScreen and macOS Gatekeeper may ask you to
confirm the first launch.

## Servers

Comic Chat: Reinked ships with current servers in its Connect dialog, and you
can add your own. Mermaid Elizabeth keeps a list of
[servers that work with Comic Chat](https://mermeliz.com/srvr_rms.htm).

## Building

### Windows client (`clients/windows/`)

Visual Studio 2022 with the Windows SDK and MFC (including its
Spectre-mitigated libraries), Python 3, Meson 1.8+, Ninja and Zig 0.17.0 for
ArmorTLS, which also unpacks the character art (no separate zlib). `CChat.exe` is 64-bit only. From the repository
root, in an x64 developer prompt:

```bat
meson setup build-mfc-x64 clients\windows --buildtype=release "-Darmor_zig=C:\deps\zig\zig.exe"
meson compile -C build-mfc-x64
meson test -C build-mfc-x64 --print-errorlogs
```

The NMAKE makefile also builds it (`nmake /f chat.mak "CFG=chat - x64 Release"`
from a `vcvars64` prompt). Both builds generate the HTML help into a `Help`
folder beside `CChat.exe`. [`clients/windows/README.md`](clients/windows/README.md)
covers the builds, the tests and the remaining limitations.

### Qt, Mac and GTK clients (`clients/portable/`)

A C++26 compiler, Qt 6 (Widgets, Network, PrintSupport, Multimedia), Python 3,
Ninja, Zig 0.17.0 and CMake 3.25+ or Meson 1.8+. GTK 4 builds the GTK app on
Linux and FreeBSD; Xcode's command-line tools build `Comic Chat.app` on macOS.

```sh
cmake -S clients/portable -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

[`clients/portable/README.md`](clients/portable/README.md) has per-platform
packages, the Mac bundles, Onyx details and call privacy.

### Classic 1.0 client (`clients/classic/`)

```bat
call "<VisualStudio>\VC\Auxiliary\Build\vcvars32.bat"
cd clients/classic
nmake /f chat.mak CFG="chat - Win32 Release"
```

### Continuous integration

GitHub Actions build every client on every push: the Windows client with Meson
for x64 (with and without the Onyx features), the Qt, GTK and Mac
clients on Linux, FreeBSD and macOS, and packaged Windows ZIPs that are
smoke-tested from random folders. The Mac and GTK jobs run each app against a
scripted IRC server and save screenshots. See
[`docs/UNOFFICIAL-RELEASE.md`](docs/UNOFFICIAL-RELEASE.md) for packaging and
releases.

## Repository layout

| Folder | What it holds |
|---|---|
| [`clients/windows/`](clients/windows/) | The Windows client: the 2.5 MFC source, modernized, with its tests, help, remastered art (`assets/remastered/`) and the original 1996–1998 art it was remastered from (`assets/original/`), and the modernized text view and URL code (`core/`). |
| [`clients/portable/`](clients/portable/) | The Qt client, the native Mac and GTK apps, their shared core (`native/`), `/sysinfo` (`sysinfo.cpp`), flood protection (`floodguard.cpp`), scripting (`scripting.cpp`, `msl.cpp`) and the version (`version.h`). The Windows client builds these shared files too. |
| [`clients/classic/`](clients/classic/) | The classic 1.0 client, building with current tools. |
| [`armortls/`](armortls/) | ArmorTLS, the TLS 1.3 adapter built from the Onyx TLS code, with its own license. |
| [`original/`](original/) | Headers and libraries the Windows builds link against, and Microsoft's companion material: the Comic Chat SDK, JChat, Betty Bot and design notes. |
| [`tests/`](tests/) | Server compatibility tests against UnrealIRCd, Solanum and InspIRCd. |
| [`scripts/`](scripts/) | Art extraction and remastering, native UI art, packaging and smoke tests. |
| [`docs/`](docs/) | Documentation and the project web page. |

## Documentation

| Document | Covers |
|---|---|
| [docs/RELEASE-NOTES.md](docs/RELEASE-NOTES.md) | What's in Comic Chat: Reinked 3.0. |
| [clients/portable/README.md](clients/portable/README.md) | The Qt, Mac and GTK clients: features, building, Onyx, calls. |
| [clients/windows/README.md](clients/windows/README.md) | The Windows client: features, building, tests, limitations. |
| [docs/MODERNIZATION.md](docs/MODERNIZATION.md) | How the classic 1.0 client was brought to current Windows. |
| [docs/CHARACTER-ART.md](docs/CHARACTER-ART.md) | Character file format and the remastering tools. |
| [docs/SCRIPTING.md](docs/SCRIPTING.md) | mIRC, Python, JavaScript, Java and Rust scripts. |
| [docs/tls.md](docs/tls.md) | TLS, ArmorTLS and post-quantum key exchange. |
| [docs/dpi-awareness.md](docs/dpi-awareness.md) | High-DPI support in the Windows clients. |
| [docs/UNOFFICIAL-RELEASE.md](docs/UNOFFICIAL-RELEASE.md) | Packaging and publishing a release. |

## History

Comic Chat began as a Microsoft Research project by David Kurlander. Version 1.0
shipped in 1996 with Internet Explorer 3.0, running on its own or inside the
browser; version 2 followed with Internet Explorer 4.0 and Windows 98, adding
multi-server support, scripting and the Comic Chat SDK. It was discontinued in
the early 2000s. Microsoft later published the source of four versions under
the MIT license.

Reinked started from those snapshots. Through 2.x they lived in this tree; for
3.0 the untouched copies (1.0 pre-release, 1.0, 2.1 beta and 2.5 beta 1) have
been removed, since the modernized clients and their original art now carry
everything that is used. They remain in this repository's git history and in
Microsoft's [microsoft/comic-chat](https://github.com/microsoft/comic-chat)
repository.

## License

Microsoft's original source and Reinked's own code are under the
[MIT License](LICENSE). Added components keep their own licenses, including the
AGPL-3.0-or-later Onyx code used by ArmorTLS; see
[`armortls/README.md`](armortls/README.md).

## Contributing

Issues and pull requests are welcome; see [CONTRIBUTING.md](CONTRIBUTING.md).
Report security problems privately as described in [SECURITY.md](SECURITY.md).

## Trademarks

Microsoft and Microsoft product names and logos, which may include Comic Chat,
may be trademarks of Microsoft Corporation. This project is an independent,
unofficial continuation and is not sponsored or endorsed by Microsoft. Use of
Microsoft trademarks or logos must follow
[Microsoft's Trademark & Brand Guidelines](https://www.microsoft.com/en-us/legal/intellectualproperty/trademarks/usage/general).
Any use of third-party trademarks or logos is subject to those third parties'
