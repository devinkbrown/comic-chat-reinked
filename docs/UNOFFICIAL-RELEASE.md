# Publishing a Comic Chat: Reinked release

Comic Chat: Reinked is a community release, not a Microsoft product. Every
download is built by GitHub Actions from a known commit, unsigned and portable.
The release notes for the current version are in
[`RELEASE-NOTES.md`](RELEASE-NOTES.md).

## What the workflows build

| Workflow | Artifact | Contents |
|---|---|---|
| **Build unofficial modern clients** (`build-modern.yml`) | `comic-chat-unofficial-modern-builds-<commit>` | The Windows ZIPs below and `SHA256SUMS.txt` |
| **Build portable client core** (`portable-client.yml`) | `comic-chat-macos` | `comic-chat-macos.dmg`, holding `Comic Chat.app` and `Comic Chat Qt.app` |
| **Build original MFC client with Meson** (`native-meson.yml`) | none | Builds and tests the x86 and x64 Windows client with Meson |

The Windows artifact contains:

- `ComicChat-2.5-beta-1-unofficial-modern-x64-preview.zip`: the main Windows
  client, x64, with ArmorTLS (TLS 1.3, post-quantum key exchange), account
  sign-in, Onyx protected rooms and calls.
- `ComicChat-2.5-beta-1-unofficial-modern.zip`: the same client for x86. It
  connects without TLS only, because ArmorTLS needs a 64-bit process.
- `ComicChat-1.0-pre-unofficial-modern.zip`: the classic 1996 client, x86.
- `SHA256SUMS.txt`.

The ZIP names keep the source folder names they are built from. Each ZIP holds
the bundled `ComicArt`, the original help file, documentation, the repository
license and a provenance notice naming the source commit. The 2.5 packages also
hold the alternate character editions in `ArtPack1`. The x64 package includes
the ArmorTLS source and license and the Zig and zlib licenses.

Before uploading, the workflow extracts each ZIP into a random path containing
spaces, starts it from an unrelated working directory and checks that it keeps
running. It also checks the executable's architecture and the expected art and
license files.

## Build the packages

1. Open the repository's **Actions** tab.
2. Run **Build unofficial modern clients** and **Build portable client core**
   on the commit to release (both also run on every push that touches them).
3. Download the Windows artifact and `comic-chat-macos` when the jobs finish.

To package the Windows builds locally, build all three executables and run
`scripts/package-modern-builds.ps1` with `-ZlibLicense` and `-ZigLicense`
pointing at those licenses. Package a clean checkout: the recorded commit URL
cannot describe local changes.

## Publish the GitHub release

1. Draft a release with a version tag such as `v3.0`.
2. Title it **Comic Chat: Reinked 3.0** (the version in
   `portable-client/version.h`).
3. Use [`RELEASE-NOTES.md`](RELEASE-NOTES.md) as the description, keeping the
   dedication at the top.
4. Attach the three ZIPs, `SHA256SUMS.txt` and `comic-chat-macos.dmg`.
5. Name the source commit and say that the builds are unsigned, so Windows
   SmartScreen and macOS Gatekeeper may ask to confirm the first launch.

No installer or code-signing material is needed. Users should extract the whole
ZIP before starting the client so `ComicArt` stays beside it.

## Bumping the version

The version lives in two places that must agree:

- `portable-client/version.h`: `COMIC_CHAT_VERSION`, used by the Qt, Mac and
  GTK clients, the IRC real name and `/sysinfo`.
- `v2.5-beta-1-modern/chatver.h`: the Windows client's file version and CTCP
  VERSION reply.

Update the bundle versions in `portable-client/CMakeLists.txt` and the Meson
`project()` version as well, then add a section to `RELEASE-NOTES.md`.
