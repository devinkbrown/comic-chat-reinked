---
description: Project guide and conventions for Comic Chat: Reinked 3.0
---

# Comic Chat: Reinked

Community-maintained continuation of Microsoft Comic Chat (1996) modernized for Windows, macOS, Linux, and FreeBSD with remastered art, TLS 1.3 post-quantum encryption via ArmorTLS, IRCv3, Onyx accounts/E2EE, flood protection, `/sysinfo`, and mIRC/multi-language scripting.

## Repository Layout

- `clients/windows/` — Modernized 2.5 MFC client (`CChat.exe`, x64), tests, help, remastered assets (`assets/remastered/`), and 1996–1998 originals (`assets/original/`).
- `clients/portable/` — Cross-platform Qt 6 client (`comic-chat-portable`), shared C++ core (`native/irc_session.cpp`, `native/comic_engine.cpp`), JXL art decoder (`jxl_jpeg.cpp`), `/sysinfo`, flood protection, and scripting.
- `clients/portable/native/macos/` — Native AppKit macOS app (`Comic Chat.app`).
- `clients/portable/native/gtk/` — Native GTK 4 Linux/FreeBSD app (`comic-chat-gtk`).
- `clients/classic/` — Classic 1.0 Windows x86 client.
- `armortls/` — Pure-Zig TLS 1.3 + OGC/Cadence/zlib-inflate adapter (`armor_tls.h`, `adapter.zig`, `onyx/`), synced from `devinkbrown/ArmorTLS` v0.2.0 (`63de4a8`, Onyx Server `0.13.0+8e945617ce8a`).
- `scripts/` — Art extraction, remastering, JPEG XL (`CCHAT-X3`) recompression (`recompress-art.py`), packaging, and smoke tests.
- `docs/` — Release notes, architecture guides, and project docs.
- `tests/` — Server compatibility tests (UnrealIRCd, Solanum, InspIRCd).

Sibling directory (outside this git repo):
- `/Users/devinbrown/.gemini/antigravity/scratch/cchat-site` — Static release site deployed to `https://eshmaki.me/cchat/`.

## Local macOS Toolchain & Builds

- **Pinned Zig compiler:** `/Users/devinbrown/.gemini/antigravity/scratch/.tools/zig-aarch64-macos-0.17.0/zig`
  - `armortls/build.py` strictly checks `zig version == "0.17.0"`. Do not use Homebrew Zig (`0.16.0`) or `0.17.0-dev` builds.
- **ArmorTLS dynamic library:**
  ```sh
  python3 armortls/build.py --zig /Users/devinbrown/.gemini/antigravity/scratch/.tools/zig-aarch64-macos-0.17.0/zig --output /tmp/libcomic_chat_armor.dylib
  ```
- **Portable / macOS Meson build:**
  ```sh
  meson setup build/portable-meson clients/portable -Darmor_zig=/Users/devinbrown/.gemini/antigravity/scratch/.tools/zig-aarch64-macos-0.17.0/zig
  meson compile -C build/portable-meson
  meson test -C build/portable-meson --no-suite keyring --print-errorlogs
  ```

## Project Rules

1. **ArmorTLS vendoring (`armortls/onyx/`):**
   - Upstream code is licensed **AGPL-3.0-or-later**; retain `armortls/onyx/LICENSE`, `armortls/onyx/NOTICE.md`, and all SPDX headers.
   - Always preserve the three Comic Chat-only modules that are not in `devinkbrown/ArmorTLS`:
     - `armortls/onyx/src/crypto/ogc_device_directory.zig`
     - `armortls/onyx/src/substrate/cadencevis_delta.zig`
     - `armortls/onyx/src/substrate/cadencevox_adpcm.zig`
   - Always preserve Comic Chat's two minimal patches in `armortls/onyx/src/crypto/tls_client.zig`:
     - `peer_leaf_sha256` leaf certificate SHA-256 capture for pinning/unverified display.
     - RFC 6066 §3 SNI handling (omit IP literals, strip trailing dot, reject IP SNI echo).
   - Use `cc_armor_group_is_post_quantum(group)` from `armortls/armor_tls.h` instead of hardcoding `0x11EC`.
2. **Build outputs:** Keep `build/` untracked; never commit generated build artifacts.
3. **Original art:** Treat `clients/windows/assets/original/` as the read-only source of truth for character templates and pose geometry.
4. **Git hygiene:** Do not push to `origin` unless explicitly requested.
