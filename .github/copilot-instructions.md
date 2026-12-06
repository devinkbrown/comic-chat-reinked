# Copilot Instructions for Comic Chat: Reinked

## Repository Layout

Comic Chat: Reinked 3.0 continues Microsoft Comic Chat. Five clients share the
original comic engine and art:

| Folder | Client | Toolchain |
|---|---|---|
| `v2.5-beta-1-modern/` | Windows `CChat.exe` (x86, x64): the 2.5 MFC client, modernized | Visual Studio 2022, Meson/Ninja or NMAKE |
| `portable-client/` | Qt 6 client for Windows, macOS, Linux, FreeBSD | C++26, CMake or Meson |
| `portable-client/native/macos/` | Native AppKit `Comic Chat.app` | Objective-C++ (C++23), CMake |
| `portable-client/native/gtk/` | Native GTK 4 `comic-chat-gtk` | C++26, CMake |
| `v1.0-pre-modern/` | Classic 1.0 client | Visual Studio 2022, NMAKE |
| `armortls/` | TLS 1.3 adapter (Onyx TLS, post-quantum hybrid) | Zig 0.17.0 |
| `artifacts/` | Headers and libraries for the Windows builds; SDK and companion tools | various |

The untouched 1996–1998 source snapshots were removed for 3.0 and remain in git
history. The original art lives in `v2.5-beta-1-modern/assets/original/`; the
remasters in `v2.5-beta-1-modern/assets/remastered/`.

Shared portable code: `portable-client/native/irc_session.*` (IRC session used
by the Mac and GTK apps), `portable-client/native/comic_engine.*` (off-screen
comic page), `portable-client/sysinfo.*` (`/sysinfo`) and
`portable-client/floodguard.*` (flood protection) and the scripting core
(`scripting.*` manager, `msl.*` mIRC interpreter, `script_process.*`,
`script_api.*`; see `docs/SCRIPTING.md`), all also compiled into `CChat.exe`
(where `mfcscript.*` and `mfcdialogs.cpp` connect them), and `portable-client/version.h` (product name, version and the
About-box dedication).

## Build System

**Windows client** (repository root, VS developer prompt):
```bat
meson setup build-mfc-x64 v2.5-beta-1-modern --buildtype=release "-Dzlib_lib=..." "-Darmor_zig=..."
meson compile -C build-mfc-x64
```
`chat.mak` (NMAKE) lists the same sources; `meson_inputs.py` reads it.

**Portable clients:**
```sh
cmake -S portable-client -B build -G Ninja && cmake --build build && ctest --test-dir build
```

## Architecture

### Comic rendering pipeline

The core of the application is a rule-based expert system that turns IRC messages into comic panels in real time:

1. **`semantic.cpp`** — Central expert system. Given an incoming message, it decides: which characters appear, their gestures/expressions, balloon type and shape, panel zoom, and whether to advance to a new panel. This is the largest and most complex file.
2. **`traj.cpp/h`**, **`vector2d.cpp/h`** — 2D character positioning and trajectory math.
3. **`avatar.cpp/h`**, **`avatario.cpp/h`** — Character sprite loading and rendering. `avbfile.cpp/h` parses the `.avb` binary format (shared with `artifacts/avtools/`).
4. **`balloon.cpp/h`** — Word balloon generation: outline splines, tail geometry, and text layout.
5. **`spline.cpp/h`**, **`splinutl.cpp`** — Spline math used for balloon outlines.
6. **`panel.cpp/h`**, **`pageview.cpp/h`** — Comic panel layout and page composition.
7. **`backdrop.cpp/h`** — Background scene rendering.
8. **`textpose.cpp`** — Text layout within balloons.

### MFC document/view framework

Follows standard MFC architecture:
- `chatdoc.cpp/h` — Document (holds chat session state)
- `chatview.cpp/h` — Primary view (renders the comic strip)
- `textview.cpp/h` — Plain-text fallback view (for non-comic mode)
- `mainfrm.cpp/h` — Main SDI frame window

In v2.5, `childfrm.cpp/h` adds MDI child frame support, and `chatbars.cpp/h` + `coolbar.cpp/h` + `tabbar.cpp/h` manage the multi-toolbar/tabbed UI.

### IRC / protocol layer

- **v1.0**: Single protocol — `irc.cpp`, `ircsock.h`, `chatprot.cpp/h`
- **v2.5**: Multi-protocol abstraction — `ircproto.cpp/h` (IRC), `nmproto.cpp/h` (NetMeeting/CB32), `protsupp.cpp/h` (shared support), `chatsrv.cpp/h` (server abstraction). The `#define CB32SUPPORT` in `nmproto.h` gates the NetMeeting path.

### OLE/COM embedding

`binddoc.cpp/h`, `binditem.cpp/h`, `bindipfw.cpp/h`, `oleobjct.cpp`, `mfcbind.cpp/h` implement an OLE Document Server so the app can be embedded in Internet Explorer 3.0/4.0. `chat.reg` / `oldchat.reg` contain the COM registration entries. `mschat.h` (v2.5) is the public COM automation interface.

### New in v2.5 vs v1.0

- **`actions.cpp/h`** — Scripted automation actions triggered by channel events
- **`rules.cpp/h`** — Channel rule sets
- **`notif.cpp/h`**, **`notipage.cpp/h`** — Notification system
- **`rtfctrl.cpp/h`**, **`rtfcmb.cpp/h`** — RTF text rendering in text view
- **`userlist.cpp/h`**, **`userinfo.cpp`** — User list management (extracted from document)
- **`mcithrd.cpp/h`** — MCI background thread for sound playback
- **`webreq.cpp/h`** — HTTP requests (avatar/backdrop downloads)
- **`filesend.cpp/h`** — File transfer
- **`jis2sjis.cpp`**, **`sjis2jis.cpp`**, **`intl.c/h`** — Japanese (Shift-JIS) and internationalization support

### Companion tools (`artifacts/`)

- **`avtools/`** — Avatar editor (`avatarfiler`), AVB file converter (`avbcvt`), record appender (`addrec`). Uses `avbfile.cpp/h` shared with v2.5.
- **`sdk/`** — Public Chat SDK with COM interfaces (`mschatpr.idl`), samples, and documentation
- **`jchat/`** — Java IRC client companion
- **`bettybot/`** — Automated chat bot
- **`xcchat/`** — ActiveX control embedding host

## Conventions

- **Precompiled headers** — All `.cpp` files must `#include "stdafx.h"` as the very first include. `chat.h` enforces this with a compile-time `#error`.
- **Units** — All drawing coordinates are in TWIPs (1440 per inch). Defined in `common.h` (v1.0) / `defines.h` (v2.5).
- **MFC class naming** — `C`-prefixed class names (`CChatDoc`, `CBalloon`, etc.), `AFX_MSG` message maps, `ON_COMMAND` / `ON_UPDATE_COMMAND_UI` macros.
- **ClassWizard markers** — `//{{AFX_` and `//}}AFX_` comment blocks are maintained by ClassWizard. Do not add or remove code inside these delimiters manually.
- **OLE registration** — Keep `chat.reg` and COM interface GUIDs consistent when modifying automation interfaces.
- **Asset paths** — Character art loads from `ComicArt\Avatars` and backdrops from `ComicArt\Backdrop` (hardcoded, backslash-separated Windows paths).
- **Character encoding** — All strings are ANSI `char*`. No Unicode or `wchar_t`. Japanese support uses runtime Shift-JIS conversion via `jis2sjis.cpp`.
- **AVB file format** — The `.avb` (avatar) and `.bgb` (background) binary formats are documented implicitly in `avbfile.h`. The `AVATAR_NOT_CLIENT` preprocessor flag enables `avbfile.cpp` for use in tools outside the chat client.
