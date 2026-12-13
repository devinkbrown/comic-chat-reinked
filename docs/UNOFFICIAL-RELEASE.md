# Publishing a Comic Chat: Reinked release

Comic Chat: Reinked is a community release, not a Microsoft product. Every
download is built by GitHub Actions from a known commit, unsigned and portable.
The release notes for the current version are in
[`RELEASE-NOTES.md`](RELEASE-NOTES.md).

## What the workflows build

| Workflow | Artifact | Contents |
|---|---|---|
| **Build unofficial modern clients** (`build-modern.yml`) | `comic-chat-unofficial-modern-builds-<commit>` | The Windows ZIPs below and `SHA256SUMS.txt` |
| **Build portable client core** (`portable-client.yml`) | `comic-chat-macos` | `comic-chat-macos.dmg`, holding `Comic Chat.app` |
| **Release** (`release.yml`) | a GitHub release | Runs both workflows above on a pushed `v*` tag and publishes their builds with `SHA256SUMS.txt` |
| **Build original MFC client with Meson** (`native-meson.yml`) | none | Builds and tests the x64 Windows client with Meson |

The Windows artifact contains:

- `ComicChat-Reinked-x64.zip`: the Windows client, `CChat.exe`, 64-bit, with
  ArmorTLS (TLS 1.3, post-quantum key exchange), account sign-in, Onyx
  protected rooms and calls, and its HTML help. There is no 32-bit build.
- `ComicChat-1.0-pre-unofficial-modern.zip`: the classic 1996 client, x86.
- `SHA256SUMS.txt`.

Each ZIP holds the bundled `ComicArt`, its help, documentation, the repository
license and a provenance notice naming the source commit. The classic client
keeps its original WinHelp file; `CChat.exe`'s `Help` folder is generated from
`clients/windows/help/*.md` by `scripts/build-help.py`. The Reinked package also
holds the alternate character editions in `ArtPack1`, the ArmorTLS source and
license and the Zig license.

Before uploading, the workflow extracts each ZIP into a random path containing
spaces, starts it from an unrelated working directory and checks that it keeps
running. It also checks the executable's architecture and the expected art and
license files.

## Publish a release

Tag the commit and push the tag:

```
git tag v3.0.1
git push origin v3.0.1
```

The **Release** workflow builds and tests the Windows and portable clients from
that commit. Only if every job passes does it publish a GitHub release named
after the tag, holding the Windows ZIPs, `ComicChat-Reinked-macOS.dmg` and a
`SHA256SUMS.txt` covering all of them; the hashes are also in the release
description. Nothing is built or uploaded by hand, so every download matches
the tagged source. File names stay the same from release to release, so
`https://github.com/devinkbrown/comic-chat-reinked/releases/latest/download/<name>`
always fetches the newest build. Check a download with
`sha256sum -c SHA256SUMS.txt --ignore-missing`
(`shasum -a 256 -c SHA256SUMS.txt --ignore-missing` on a Mac).

To package the Windows builds locally, build all three executables and run
`scripts/package-modern-builds.ps1` with `-ZigLicense` pointing at the Zig
license. Package a clean checkout: the recorded commit URL
cannot describe local changes.

Afterwards, edit the release to paste the new section of
[`RELEASE-NOTES.md`](RELEASE-NOTES.md) above the hashes if you want it there.

No installer or code-signing material is needed. Users should extract the whole
ZIP before starting the client so `ComicArt` stays beside it.

## Bumping the version

The version lives in two places that must agree:

- `clients/portable/version.h`: `COMIC_CHAT_VERSION`, used by the Qt, Mac and
  GTK clients, the IRC real name and `/sysinfo`.
- `clients/windows/chatver.h`: the Windows client's file version and CTCP
  VERSION reply.

Update the bundle versions in `clients/portable/CMakeLists.txt` and the Meson
`project()` version as well, then add a section to `RELEASE-NOTES.md`.
