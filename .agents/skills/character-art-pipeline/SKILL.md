---
name: character-art-pipeline
description: >-
  Use this skill when generating, repairing, re-placing, or rebuilding Comic Chat: Reinked
  character paintings, background art, or 8x JPEG XL (CCHAT-X3) asset packs.
---

# Character Art Pipeline

Comic Chat: Reinked remasters the 1996–1998 character and background art at high resolution and stores 8x paintings losslessly recompressed as JPEG XL (`CCHAT-X3` format).

## Image Generation (`muse` CLI)

Use the `muse` CLI on the user's server (`ssh kain@eshmaki.me`, binary `~/.local/bin/muse`, Max tier) rather than code-drawing art:

- Tool: `muse.image_generation` (accepts `prompt` and optional `image_paths` reference images).
- Headless invocation:
  ```sh
  muse exec --reasoning-effort low --approval-mode never "Use muse.image_generation exactly once with image_paths [...] and this prompt: ... then copy the PNG to <path>"
  ```
- Output is `1920x1280` (occasionally a JPEG saved with a `.png` extension) with the subject re-framed; register it back by matching figure bounds before use.

## Pipeline Steps

1. Generate artwork on a solid magenta background into a scratch directory.
2. Place sprites onto character templates:
   - `chars/place.py R SCRATCH <name> <template>` (rewrites `final/<name>`; save and restore `character.json` around it).
3. Rebuild character `.avb` and icons:
   - `scripts/build-character.py final/<name>`
   - `scripts/colour-icons.py --force <avb>`
4. Recompress 8x paintings losslessly to JPEG XL (`CCHAT-X3`) when updating bundled assets:
   - `python3 scripts/recompress-art.py`
5. Rebuild portable art resources and verify tests:
   - Touch `clients/portable/scripts/build_art_resources.py`
   - `meson compile -C build/portable-meson`
   - `meson test -C build/portable-meson --no-suite keyring`
6. Visually inspect contact sheets (`chars/review.py` -> `chars/rv/*.png`).

## Known Pitfalls

- **Templates:** Always take templates from `clients/windows/assets/original/<pack>/`, never from built output, or joints drift on every rebuild.
- **Aspect ratio:** The image tool squashes tall references to 3:2 — pad tall references onto a wide magenta canvas before passing them in `image_paths`.
- **Hallucinated hands/hair:** It may invent hands on heads (Tiki masks, Xeno) or loose hair curls (Mrs Claus). Explicitly state `"NO hands"` and compare each head against the 1996 monochrome drawing rather than a prior color remaster (e.g., Xeno wink/sleepy expressions).
- **Magenta pockets & stray strands:** Enclosed magenta pockets survive keying — run `chars/demag.py` (`APPLY=1`, skip `rainbow`). Run `chars/thin.py` to strip thin floating strands. Both edit `final/` PNGs directly, so re-running `place.py` undoes them (same for Xeno `faces2_002`, enlarged 1.25x on a canvas grown with `{"dy":15}`).
- **Art-pack locations:** Sage, Rebecca, and Scotty live in `clients/windows/artpack1/`, not `comicart/`.
- **Bundle sizing:** 4x matches 8x visually in compact bundles; JPEG XL (`CCHAT-X3`) losslessly reduces 8x painting sizes significantly.
