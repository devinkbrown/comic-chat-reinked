# Comic Chat: Reinked

**Comic Chat: Reinked** is an unofficial, community-maintained continuation of
Microsoft Comic Chat. It is not affiliated with, endorsed by or supported by
Microsoft. Microsoft released the original Comic Chat source under the MIT
license; this repository preserves those historical snapshots and modernizes
the 2.5 client, its comic engine and its art for current systems.

Microsoft Comic Chat is a Microsoft-developed Internet Relay Chat (IRC) client released in 1996 that rendered conversations as automatically generated comic strips. Instead of plain text, users communicated through cartoon avatars with messages displayed in speech bubbles inside dynamically composed comic panels. The application used an expert system to determine character placement, gestures, facial expressions, balloon shape, and panel layout in real time. It shipped as part of Internet Explorer 3.0 and was later bundled with Windows 98 and MSN before being discontinued in the early 2000s.

![Comic Chat](v1.0-pre/client/readme.gif)

## About This Repository

This repository contains three kinds of code:

- **Historical snapshots** (`v1.0-pre/`, `v1.0/`, `v2.1b/`, `v2.5-beta-1/`, `artifacts/`) exactly as Microsoft published them.
- **The original 2.5 Windows client under modernization** (`v2.5-beta-1-modern/`): Win32 and x64 builds, per-monitor DPI awareness, verified TLS through ArmorTLS, IRCv3 and Onyx account and protected-room support.
- **A portable Qt 6 client** (`portable-client/`) for Windows, macOS, Linux and FreeBSD that reuses the original comic engine and original-format art, with Onyx accounts, protected rooms and room voice and video calls.
- **Native front ends** on the same core: a Cocoa/AppKit `Comic Chat.app` for macOS and a GTK 4 `comic-chat-gtk` for Linux and FreeBSD, with the original layout and the remastered icons.

All modern code is preview quality. See the release notes and verification reports for what has and has not been tested.

## Table of Contents

- [Comic Chat: Reinked](#comic-chat-reinked)
  - [About This Repository](#about-this-repository)
  - [Table of Contents](#table-of-contents)
  - [How Comic Chat Works](#how-comic-chat-works)
  - [Download Comic Chat](#download-comic-chat)
  - [IRC servers](#irc-servers)
  - [Repository Structure](#repository-structure)
    - [Version notes](#version-notes)
  - [Building](#building)
    - [Original build (Visual C++ 4.x)](#original-build-visual-c-4x)
    - [Modernized build (Visual Studio 2022)](#modernized-build-visual-studio-2022)
    - [Portable Qt client](#portable-qt-client)
    - [Cloud builds](#cloud-builds)
    - [A note on the modernized folders](#a-note-on-the-modernized-folders)
    - [Original build requirements](#original-build-requirements)
  - [History](#history)
  - [License](#license)
  - [Contributing](#contributing)
  - [Trademarks](#trademarks)

## How Comic Chat Works

As users type messages, each Comic Chat client automatically determines:

- Which characters to place in each panel
- Gestures and facial expressions based on message content
- Character placement and orientation
- Word balloon shape, outline, and layout
- When to advance to a new panel
- Zoom factor for each panel

The application connects to standard IRC servers and is fully interoperable with text-based IRC clients. Non-Comic Chat users are automatically assigned characters so the entire conversation is rendered graphically.

## Download Comic Chat

- **Reinked preview builds** of the portable Qt client for Windows x64, Ubuntu 24.04, Alpine Linux and FreeBSD 15 are on this repository's [Releases](https://github.com/devinkbrown/comic-chat-reinked/releases) page, each with its matching source archive and a verification report.
- **The original Microsoft Comic Chat 2.5** is available from [Mermaid Elizabeth's Microsoft Chat Resources Link Page](https://mermeliz.com/). This is the version that shipped in the early 2000s.
- **Microsoft's unofficial modern builds** of versions 1.0 and 2.5b1 are published in the [microsoft/comic-chat releases](https://github.com/microsoft/comic-chat/releases/tag/unofficial-modern-builds-2026-07).

## IRC servers

Mermaid Elizabeth maintains a list of [IRC servers](https://mermeliz.com/srvr_rms.htm) that work with Comic Chat.

## Repository Structure

This repository contains source snapshots spanning the development history of Comic Chat, from a 1996 pre-release through the 2.5 beta. The **`*-modern`** folders build on those snapshots for current Windows systems; the portable Qt preview reuses parts of the original 2.5 comic engine and original-format art.

| Folder | Date | Description |
|--------|------|-------------|
| [`v1.0-pre/`](v1.0-pre/) | August 1996 | Pre-release source snapshot (rup 206 "Beta 2") — [README](docs/v1.0-pre/README.md) |
| [`v1.0/`](v1.0/) | August 1996 | Comic Chat 1.0 release source — [README](docs/v1.0/README.md) |
| [`v2.1b/`](v2.1b/) | February 1998 | Comic Chat 2.1 beta source — [README](docs/v2.1b/README.md) |
| [`v2.5-beta-1/`](v2.5-beta-1/) | June 1998 | Comic Chat 2.5 beta 1 source — [README](docs/v2.5-beta-1/README.md) |
| [`artifacts/`](artifacts/) | January 1998 | SDK, companion tools, JChat, documentation |
| [`v1.0-pre-modern/`](v1.0-pre-modern/) | 2026 | Modernized v1.0-pre: builds with current Visual Studio, DPI-aware UI scaling, native TLS |
| [`v2.5-beta-1-modern/`](v2.5-beta-1-modern/) | 2026 | Original 2.5 MFC client under modernization: Win32 and x64 builds, per-monitor DPI awareness, remastered art and modern IRC support |
| [`portable-client/`](portable-client/) | 2026 | Qt-based Windows, macOS, Linux and FreeBSD preview using original comic-engine components and art formats |
| [`docs/`](docs/) | — | Modernization write-ups and documentation |

See [`file dates.txt`](file%20dates.txt) for the original file modification timestamps from each archive.

### Version notes

- **v1.0-pre** and **v1.0** share the same internal version number (`rup 206, "Beta 2"`) but differ in ~99 of 111 shared source files. `v1.0` adds build infrastructure (`build/`, `help/`, `setup/`, `shared/`).
- **v2.1b** and **v2.5-beta-1** include an IRC protocol layer with multi-server support, OLE automation for scripting, and the Art Pack 1 character set in addition to the original characters.
- **artifacts/** contains the Comic Chat SDK, JChat (a Java client), the Betty Bot sample, xcchat, and internal design documents.

## Building

### Original build (Visual C++ 4.x)

All versions target Win32 (x86) using Visual C++ 4.x with MFC and NMAKE makefiles.

**v1.0-pre and v1.0:**
```batch
cd v1.0/client
NMAKE /f "chat.mak" CFG="chat - Win32 Release"
```

**v2.5-beta-1:**
```batch
cd v2.5-beta-1
NMAKE /f "chat.mak" CFG="chat - Win32 Release"
```

A `.mdp` (Visual C++ 4.x) project file is included in `v1.0-pre/client/` and `v1.0/client/` for IDE use.

### Modernized build (Visual Studio 2022)

`v1.0-pre-modern/` builds with a current Visual Studio C++/MFC toolchain and runs on modern high-DPI Windows:

```bat
call "<VisualStudio>\VC\Auxiliary\Build\vcvars32.bat"
cd v1.0-pre-modern
nmake /f chat.mak CFG="chat - Win32 Debug"
```

The modernization covers build fixes (legacy C++, MFC/OLE macro clashes, linker libs), **DPI-aware rendering and UI scaling**, several **UX fixes** (mouse-wheel scrolling, panels-per-row auto-fit, balloon word-wrap), and optional **native TLS** for connecting to modern IRC networks. See [`docs/MODERNIZATION.md`](docs/MODERNIZATION.md) for details.

`v2.5-beta-1-modern/` brings the more advanced **Comic Chat 2.5 beta-1** (June 1998) client — which originally built with the Windows NT DDK `BUILD.EXE` system — up on the modern toolchain with its own clean `nmake` makefile:

The Win32 build uses Visual Studio's x86 C++ and static MFC components and the bundled x86 zlib. The x64 build uses the x64 C++ and static MFC components, a static x64 zlib, Python 3, and Zig 0.17.0 on `PATH` to build and link the ArmorTLS adapter. Both targets use MSVC's latest available C++ language mode through `/std:c++latest`.

```bat
call "<VisualStudio>\VC\Auxiliary\Build\vcvars32.bat"
cd v2.5-beta-1-modern
nmake /f chat.mak CFG="chat - Win32 Release"    REM everyday use
nmake /f chat.mak CFG="chat - Win32 Debug"      REM asserts + TRACE for DebugView
```

The 2.5 client declares **PerMonitorV2 DPI awareness** and scales its original comic view and controls, including the refreshed toolbar and expression wheel. It also supports mouse-wheel scrolling and automatic panel fitting. See [`v2.5-beta-1-modern/README.md`](v2.5-beta-1-modern/README.md) for build instructions and current limitations.

### Portable Qt client

The portable client needs a C++26 compiler, Qt 6 (Widgets, Network, PrintSupport, Multimedia), libsecret on Linux and FreeBSD, Python 3, Ninja, Zig 0.17.0 and either CMake 3.25+ or Meson 1.8+.

```sh
cmake -S portable-client -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

See [`portable-client/README.md`](portable-client/README.md) for features, Onyx protocol details, call privacy, macOS build steps and per-platform package names.

### Cloud builds

The manually triggered **Build unofficial modern clients** GitHub Actions
workflow builds both modernized clients on a pinned Windows runner, including an
x64 preview of the 2.5 client. It packages the executables with their art and
documentation, smoke-tests the extracted ZIPs from random folders, and uploads
the unofficial builds with SHA-256 hashes.
Fork owners can enable Actions and run the workflow without any secrets. See
[`docs/UNOFFICIAL-RELEASE.md`](docs/UNOFFICIAL-RELEASE.md) for the packaging and
manual release process.

### A note on the modernized folders

The original historical sources remain available for reference. The `*-modern` folders are ongoing unofficial builds, and the portable client is a preview; feature parity and testing are still in progress. Their changes include:

- Getting it to **build with a current Visual Studio / MFC toolchain** on a normal developer machine (the original Visual C++ 4.x and NT DDK `BUILD.EXE` systems are long gone).
- **Display scaling** so the window and its controls are legible on today's high-DPI monitors.
- A handful of modern-Windows compatibility fixes — Common Controls v6 for the toolbar, modern RichEdit/CRT behavior, IRC parsing that works with present-day servers, and short-circuiting the long-dead Microsoft art-download servers in favor of the bundled art.

The work is still in progress. The 2.5 Windows client supports per-monitor DPI awareness and verified TLS in its x64 build; see its README for the remaining limitations. Portable feature parity and physical-device testing are ongoing.

### Original build requirements

- Visual C++ 4.x (or compatible NMAKE toolchain)
- MFC 4.x libraries
- Windows 95 or Windows NT 4.0
- 486 processor, 8 MB RAM, 256-color video (minimum)

## History

Comic Chat was originally a Microsoft Research project developed by DJ Kurlander. The 1.0 release shipped in June 1996 bundled with Internet Explorer 3.0 and could run standalone or embedded as an OLE server within the browser. Version 2.0 shipped with Internet Explorer 4.0 and Windows 98 in 1997–1998, adding multi-server support, OLE scripting, and the Comic Chat SDK for third-party bots and extensions. The application was discontinued in the early 2000s as graphical chat gave way to instant messaging.

## License

Microsoft's original source is licensed under the [MIT License](LICENSE). Added
components retain their own licenses, including the AGPL-3.0-or-later Onyx code
used by the ArmorTLS adapter; see [`armortls/README.md`](armortls/README.md).

## Contributing

Issues and pull requests are welcome. See [CONTRIBUTING.md](CONTRIBUTING.md). Report security problems privately as described in [SECURITY.md](SECURITY.md).

## Trademarks

Microsoft and Microsoft product names and logos, which may include Comic Chat, may be trademarks of Microsoft Corporation. This project is an independent, unofficial continuation and is not sponsored or endorsed by Microsoft. Use of Microsoft trademarks or logos must follow [Microsoft's Trademark & Brand Guidelines](https://www.microsoft.com/en-us/legal/intellectualproperty/trademarks/usage/general). Any use of third-party trademarks or logos is subject to those third parties' policies.
