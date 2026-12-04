# Creating an unofficial modern build release

The repository's modernized clients are historical worked examples, not official
product releases. GitHub Actions can produce three unsigned, portable ZIP files for
archivists, educators, and people experimenting with forks.

## Build the packages

1. Open the repository's **Actions** tab.
2. Select **Build unofficial modern clients**.
3. Choose **Run workflow** on the commit to package.
4. Download the `comic-chat-unofficial-modern-builds-*` artifact after the job
   finishes.

The artifact contains:

- `ComicChat-1.0-pre-unofficial-modern.zip`
- `ComicChat-2.5-beta-1-unofficial-modern.zip`
- `ComicChat-2.5-beta-1-unofficial-modern-x64-preview.zip`
- `SHA256SUMS.txt`

The first two ZIPs contain x86 executables; the third contains an x64 preview
with verified ArmorTLS transport and account sign-in. Each includes bundled
`ComicArt`, the original help file, documentation, the repository license, and
a provenance notice. The 2.5 packages also retain alternate editions in the
separate `ArtPack1` directory. The x64 package includes the ArmorTLS source and
license plus the Zig and zlib licenses. The workflow extracts each ZIP into a
random path containing spaces, launches it with an unrelated working directory,
and verifies that it remains running. It checks the PE architecture and expected
art and license files as well.

To invoke `scripts/package-modern-builds.ps1` locally after building all three
executables, pass `-ZlibLicense` and `-ZigLicense` with the respective dependency
license paths. Use a clean source revision or provide corresponding source for
local changes; the recorded commit URL alone cannot describe a dirty checkout.

## Publish the manual GitHub release

1. Draft a new release with a date-based tag such as
   `unofficial-modern-builds-YYYY-MM`.
2. Use a title such as **Unofficial modern builds - Month YYYY**.
3. Mark the release as a **pre-release**.
4. Attach the ZIP files and `SHA256SUMS.txt`.
5. Identify the source commit and state that the executables are unsigned,
   unsupported archival builds rather than an official Microsoft product
   release.

No installer or code-signing material is required. Users should extract an
entire ZIP before running the executable so `ComicArt` remains beside it.
