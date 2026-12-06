# Contributing

Contributions to Comic Chat: Reinked are welcome. This is an unofficial
community project; Microsoft's CLA process does not apply.

- Work in the client you are changing: `clients/windows/` (Windows),
  `clients/portable/` (Qt, plus the native Mac and GTK apps under
  `clients/portable/native/`), `clients/classic/` (classic 1.0), `armortls/`,
  `scripts/` or `docs/`.
- A feature that belongs in every client (as Panels per Row and `/sysinfo` do)
  should land in all of them, sharing code in `clients/portable/` where it can.
- The original 1996–1998 art in `clients/windows/assets/original/` is the
  source for the remasters; change it only to fix a genuine extraction error.
- Microsoft's original code is MIT-licensed. Onyx-derived code is
  AGPL-3.0-or-later. Contributions are accepted under the license of the
  files they change.
- Include tests with behavior changes, and run the relevant CTest or Meson
  suites before opening a pull request. User-visible changes should update the
  README of the client they touch and, for a release, `docs/RELEASE-NOTES.md`.

Participation is governed by the [Code of Conduct](CODE_OF_CONDUCT.md).
