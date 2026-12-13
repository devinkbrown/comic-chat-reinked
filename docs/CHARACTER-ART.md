# Remastering original Comic Chat characters

The production renderer still loads AVBs, chooses an expression or gesture, joins the selected face and torso, and draws their masks, nimbus and backdrop. A remaster supplies new drawings for those existing pose records. The original AVBs stay under `clients/windows/assets/original/comicart` and `clients/windows/assets/original/artpack1`.

## Prepare an edit

Use Python 3.10 or newer with Pillow 9.1 or newer. Run from the repository root.

```powershell
python scripts/remaster-comic-art.py export clients/windows/assets/original/comicart/bolo.avb work/bolo-poses
```

Each PNG is one original registered component. A complex character has separate face and torso PNGs. A simple character has whole-body PNGs. The registration manifest identifies each record's original emotion, intensity, attachment coordinates and dimensions. For faces the six coordinates are the neck attachment x/y, its delta x/y, and the balloon target x/y. Torso coordinates locate the neck. Simple-body coordinates locate the balloon target.

Use the exported PNG as the reference for that specific painting. Keep its canvas origin, direction, silhouette, expression, gestures and attachment points. A 2× painting uses exactly twice the original width and height, with all its features in the same proportional positions. The tool also accepts 1× and 4×. Paint the actual detail at the intended resolution. Leave the transparent margin in its original position. The packer clips paint to the original footprint and composites translucent paint on white for the engine's bitmap operations. The original mask and nimbus still control the silhouette and layer order. A full-body concept painting alone does not contain the registered layers needed by a complex character.

## Build and use a native AVB

Edit the exported PNGs in place and keep their filenames. Omitted or unchanged layers retain their original source bytes. The command requires the registration manifest and an output filename that does not exist.

```powershell
python scripts/remaster-comic-art.py pack clients/windows/assets/original/comicart/bolo.avb work/bolo-poses work/bolo-remastered.avb
```

If newly drawn contours cross the original silhouette, pass `--use-edited-silhouette` after the output path. This mode requires a registered PNG with transparent margins. It derives coverage from its alpha and measures the original white nimbus from the outer edge of the character ink. The same registered canvas and joint coordinates apply. Inspect the packed character against a colored backdrop to check the hands, shoulders, feet and white rim.

To add a small feature to one existing silhouette, pass `--extend-silhouette faces2_000.png`. The named PNG must have a native source mask and nimbus. This option retains their original pixels and extends them where the PNG adds opaque coverage. The added feature uses the original nimbus width. With `--follow-shared-poses`, records using the same edited layer also use its extended mask. Repeat the option for each additional edited silhouette.

Install the resulting file under its original basename, for example `comicart/bolo.avb`, in a **separate copy** of the client. This preserves the filename used by existing characters. The packer retains all pose records and anchor values. It appends replacement bitmaps and updates the resource pointers for edited records. It expands an embedded two-bit monochrome mask into the original renderer's separate mask and nimbus bitmaps when a color drawing needs them.

Every edited drawing includes a standard, native-size BMP. For a 2× or 4× painting, the packer appends a detail plane immediately after the BMP's declared file size. Stock clients read the base BMP. The modern Windows renderer draws the detail pixels when the destination exceeds the original dimensions, using the same destination coordinates and raster operation. Layout continues to use the base dimensions.

The packer uses lossless zlib compression when it reduces the stored file size. Each optional plane starts with an eight-byte ASCII marker, a little-endian 32-bit scale and a little-endian 32-bit decoded byte count. Compressed planes add a little-endian 32-bit stored byte count followed by one zlib stream. Both stored and decoded sizes are limited to 64 MiB per plane. The Windows renderer and Qt resource builder fall back to the base BMP when optional data is missing, truncated, inconsistent with the canvas dimensions or fails decompression.

| Pixel format | Raw marker | Zlib marker |
| --- | --- | --- |
| Color drawing, BGR24 | `CCHAT-HD` | `CCHAT-Z3` |
| Mask or nimbus, 1 bit per pixel | `CCHAT-M1` | `CCHAT-Z1` |

An 8x painting may instead be stored as one JPEG, marker `CCHAT-J3`: the scale, the
decoded byte count of the BGR24 rows it stands for (for checking the canvas), the
JPEG's byte count and the JPEG. At 8x a JPEG is about a fifth of the zlib plane. The
Qt clients bundle it as it is; the Windows renderer decodes it with the Windows
Imaging Component.

The shipped 8x paintings use marker `CCHAT-X3` instead: the same header, then that
JPEG losslessly recompressed as JPEG XL (`cjxl --lossless_jpeg=1`), about a fifth
smaller again. Every client rebuilds the original JPEG, byte for byte, with libjxl
(`clients/portable/jxl_jpeg.cpp`) and decodes it as before, so the pictures are
exactly the JPEG paintings. The Windows client delay-loads `jxl.dll` and draws the
base BMP if it is missing. Building needs libjxl: pkg-config's `libjxl`, or on
Windows an unpacked libjxl release named by `JXL_ROOT` (nmake), `-Djxl_root`
(Meson) or `-DJXL_ROOT` (CMake). The Python art scripts read X3 planes back as
the JPEG with libjxl's `djxl`, on `PATH` or in the folder `JXL_TOOLS` names.

`scripts/recompress-art.py` turns `CCHAT-J3` planes into `CCHAT-X3`, keeping a
plane only if `djxl` gives back the identical JPEG and checking every pose of the
rewritten file against the original. Run it after a tool writes new J3 planes;
planes already in X3 are left alone.

Pixels are in bottom-up rows padded to four bytes. Mask bit 0 is black and bit 1 is white. Use `--raw-detail` to reproduce the uncompressed format for earlier HD-capable builds.

## 8x paintings

`scripts/redraw-8x.py` redraws every 4x painting at 8x with Codex's astra
model, in tiles that add only fine detail to the existing painting, and writes
them back as `CCHAT-J3` planes with 8x masks; see its help for the steps. Run
`scripts/recompress-art.py` afterwards to store them as `CCHAT-X3`.
Rebuilding a character from `assets/remastered` brings it back to 4x.

The 8x white outline is redrawn at an even width around the figure, as wide
as the 4x outline on average: the 4x outline planes step in places, which
showed as stairs on large screens. A tile that the image service's safety
check refuses (a few cropped torsos) is left to the painting: that piece keeps
the smooth enlargement of the 4x painting, and the script prints `blocked`.

## Character icons

The icon in each AVB (member lists, character pickers and the title panel's
cast) is a colour head cut from the character's own painting. After packing a
character, rebuild its icon; the script needs only the standard library.

```powershell
python scripts/colour-icons.py --force path/to/character.avb
```

A whole-body character also needs a head box in the script's `HEADS` table.

## Verify

```powershell
python -m unittest discover -s scripts -p "test_*comic_art.py"
```

The modern Bolo AVB includes 18 registered paintings covering all 12 original face records and all 11 original torso records. The archive shares a neutral face between records 0, 1 and 2, a sideways grin between faces 3 and 4, the hands-behind-back gesture between torsos 3 and 4, and the walking gesture between torsos 6 and 7. The remastered AVB keeps these shared references, all original attachment coordinates, emotion and intensity values, and the original mask and nimbus for each pose.

Anna uses 11 distinct face paintings and 10 torso paintings across 18 face and 16 torso records. The neck and collar belong to each torso. The head covers the top of the neck. The attachment points in `characters/anna/character.json` are absolute 1× coordinates on each painting. Shared poses use the same joint. The original `registration.json` describes the 1996 layers.

To rebuild Anna at 4×, run `python scripts/build-character.py clients/windows/assets/remastered/characters/anna` and then `python scripts/colour-icons.py --force clients/windows/comicart/anna.avb`. The 8× pass above replaces the 4× detail planes and preserves the 1× bitmaps and joints.

Armando uses nine distinct face paintings and nine distinct torso paintings across 12 face and 11 torso records. The paintings retain his original beret, round sunglasses, goatee, dark turtleneck and sandals. All 23 records retain their original anchors, emotion and intensity values, coverage masks and nimbus bitmaps. Use `armando.avb` and `characters/armando` in the rebuild command below.

Buck uses 14 face paintings and 11 torso paintings across 27 records. Cro uses 10 face paintings and nine torso paintings across 26 records. His final raised-hand gesture has a nimbus bitmap and an ink drawing. The packer supports color inside the original nimbus on this pose and retains its existing resource offsets for both mask and nimbus.

Dan uses 17 face paintings and seven torso paintings across 28 records. Denise uses 12 face paintings and eight torso paintings across 27 records. Their original shared gestures, attachment coordinates, and mask and nimbus geometry are preserved.

Kirby uses 12 face paintings and 13 torso paintings across 28 records. Lynnea uses 14 face paintings and 12 torso paintings across 35 records. Her sunglasses sit on her forehead in face record 1 and over her eyes in the remaining faces.

Margaret uses 15 face paintings and nine torso paintings across 33 records. Her cream headband, nape curls, striped athletic pants and slip-on shoes follow the archived drawings.

Art Pack 1 includes Maynard's nine face paintings and eight torso paintings across 41 records. The arched neck belongs to his torso. The ear, muzzle and expression come from the selected face. Rebuild his AVB from `clients/windows/assets/original/artpack1/maynard.avb` using the `characters/maynard` layer directory and `--follow-shared-poses`.

Kwensa uses ten face paintings and eight torso paintings across 34 Art Pack 1 records. All eight body paintings include the necklace and neck attachment. Her headdress and earrings belong to the face layer.

Kevin uses nine face paintings and eight torso paintings across 28 Art Pack 1 records. His resting face, shared by records 0 and 1, holds a small rolled joint. Those two records extend the original mask and nimbus at the lip. Rebuild this version with the following command. For the included plain-mouth variant, copy `variants/plain-mouth/faces2_000.png` over the resting face in a working copy of the layers and omit the silhouette extension.

```powershell
python scripts/remaster-comic-art.py pack clients/windows/assets/original/artpack1/kevin.avb clients/windows/assets/remastered/characters/kevin work/kevin.avb --follow-shared-poses --extend-silhouette faces2_000.png
```

The alternate Art Pack 1 editions of Bolo, Cro, Denise and Lynnea have 30, 30, 32 and 40 pose records respectively. Their files have the same basenames as the base characters. The edition builder registers 74 existing paintings to each alternate drawing's original canvas using the original ink bounds. Denise's additional wink has its own registered painting. The per-edition maps identify the matched drawings and pin the two source AVB hashes. Rebuild an alternate AVB with its own masks, nimbus, emotion tables and attachment points by substituting its name in this command.

```powershell
python scripts/build-artpack-variants.py denise work/denise-artpack.avb
```

Rebuild the modern AVB from the archived original and the registered paintings:

```powershell
python scripts/remaster-comic-art.py pack clients/windows/assets/original/comicart/bolo.avb clients/windows/assets/remastered/characters/bolo work/bolo-remastered.avb --follow-shared-poses
```

`--follow-shared-poses` lets an omitted record use the edited PNG of a record with identical original drawing, mask, nimbus, format and palette references. Explicit files take precedence. The packer stores identical replacement bitmaps once and points the corresponding pose records to those bytes.

With the Visual Studio MFC component, run the avatar GDI regression from an x64 Visual Studio developer PowerShell with Zig 0.17.0 on PATH (or pass `-Zig`).

```powershell
./clients/windows/tests/test-avatar-art.ps1
```

## Remastering a backdrop

The original seven base BGBs and two Art Pack 1 BGBs each contain one opaque drawing. Their registered PNGs and source hashes are in `clients/windows/assets/remastered/backgrounds`. The registration manifest records the original dimensions, painting dimensions and rebuilt BGB hash. Clouds uses a 1280 × 960 painting on its original 640 × 480 canvas. The other eight paintings use 4× registration. Yellow retains the original uniform RGB value (225, 238, 68).

```powershell
python scripts/remaster-comic-art.py pack-backdrop clients/windows/assets/original/comicart/room.bgb clients/windows/assets/remastered/backgrounds/room.png work/room.bgb
```

Use `clients/windows/assets/original/artpack1` for Den and Volcano. The command writes a new file, retaining the original BGB header and other records. The base BMP has the original dimensions, and the optional detail plane follows it. A larger native camera crop uses the same rounded source rectangle in detail pixels. Classic clients draw the base BMP. The unmodified background archives are the inputs for a reproducible rebuild.

## Windows interface artwork

The original Windows resource table uses eleven application, document and status icons. The original `res` directory also contains 39 bitmap files covering toolbars, status images, the expression wheel and dialog illustrations. The two additional BMPs under `artpack1/archive` are background source art for the Den and Volcano BGBs.

The modern source paintings live in `clients/windows/assets/remastered/ui`. Its `glyphs` directory provides named transparent PNGs for shared command icons. The eight wheel DIBs have four times the original linear resolution. The Windows client loads multi-size icon groups by each command's original toolbar index. The PerMonitorV2 Windows process selects 16, 20 or 24 logical-pixel toolbar frames according to available width and loads a physical icon frame for the current monitor. Its compact layout wraps original command groups. The registered status, room-tab and wheel artwork also resizes on monitor changes. The bitmap strips retain their original dimensions, system-color palettes and transparency keys.

Rebuild the Windows resources with Python and Pillow, then run their contract tests.

```powershell
python scripts/build-native-ui-art.py
python -m unittest discover -s scripts -p test_native_ui_art.py
```
