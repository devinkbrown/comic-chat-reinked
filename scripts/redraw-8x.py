#!/usr/bin/env python3
"""Redraw the character paintings at 8x with Codex's astra model.

    python3 scripts/redraw-8x.py extract WORK          every 4x painting -> WORK/in (+ manifest.json)
    python3 scripts/redraw-8x.py plan WORK             tiles to draw -> WORK/jobs.txt
    python3 scripts/redraw-8x.py gen WORK AVB OFF I    draw one tile with astra (codex exec)
    python3 scripts/redraw-8x.py compose WORK AVB OFF  tiles -> WORK/out/AVB/OFF.png at 8x (+ OFF.json scores)
    python3 scripts/redraw-8x.py compose-ready WORK    compose every painting whose tiles are all drawn
    python3 scripts/redraw-8x.py write WORK AVB        8x paintings -> clients/windows/<pack>/AVB.avb

Run the tiles in parallel, e.g.
    xargs -P 12 -L 1 sh -c 'python3 scripts/redraw-8x.py gen WORK $0 $1 $2' < WORK/jobs.txt

Astra returns about 1.5 megapixels per image, so each 4x painting is cut into
tiles of at most TILE x TILE 4x pixels, overlapping by OVER, and each tile comes
back at 2x (8x). Compose lines each tile up with the 4x painting (phase
correlation, as a whole and then block by block) and keeps only the tile's fine detail (above a Gaussian of SIGMA
8x pixels) on top of the smoothly enlarged 4x painting, feathering the overlaps:
a tile adds lashes, strands, fabric and crisp lines, but cannot move, recolour or
seam the art. Write stores the painting as a JPEG detail plane ("CCHAT-J3", scale
8) and the 4x mask and aura enlarged smoothly to 8x ("CCHAT-Z1"); the 1x planes and
every joint stay as they were. Offsets name the paintings, so extract and write
must see the same AVB: run write before anything else edits it.
Needs Pillow and numpy, and the codex CLI for gen.
"""
import io, json, runpy, struct, subprocess, sys, time, zlib
from pathlib import Path
import numpy as np
from PIL import Image, ImageFilter

ROOT = Path(__file__).resolve().parents[1]
BUILD = runpy.run_path(str(ROOT / "clients/portable/scripts/build_art_resources.py"), run_name="art")
CODEC = BUILD["codec"]


def extract(out):
    repo = ROOT
    def img(blob):
        return Image.open(io.BytesIO(blob))

    manifest = []
    for pack in ("comicart", "artpack1"):
        for avb in sorted((repo / "clients/windows" / pack).glob("*.avb")):
            report = CODEC["inventory"].parse_file(avb)
            data = avb.read_bytes()
            palette = report["metadata"].get("global_palette_rgb")
            seen = set()
            for r in report["pose_records"]:
                off = r["image_offsets"][0]
                if not off or off in seen:
                    continue
                seen.add(off)
                p = BUILD["read_planes"](data, r, palette)
                if "drawingHD" not in p or "maskHD" not in p or p["drawingHD"][:2] != b"BM":
                    continue
                d = img(p["drawingHD"]).convert("RGB")
                if d.width != 4 * img(p["drawing"]).width:
                    continue
                m = np.array(img(p["maskHD"]).convert("L")) < 128  # black = covered
                a = np.array(d)
                a[~m] = (255, 0, 255)
                folder = out / "in" / avb.stem
                folder.mkdir(parents=True, exist_ok=True)
                Image.fromarray(a).save(folder / f"{off}.png")
                Image.fromarray((m * 255).astype(np.uint8)).save(folder / f"{off}.mask.png")
                manifest.append({"pack": pack, "avb": avb.stem, "offset": off, "table": r["table"],
                                 "w": d.width, "h": d.height})
    (out / "in").mkdir(parents=True, exist_ok=True)
    (out / "in/manifest.json").write_text(json.dumps(manifest, indent=0))
    print(len(manifest), "paintings from", len({m["avb"] for m in manifest}), "characters")


TILE, OVER, SIGMA = 560, 96, 3.0
MAGENTA = (255, 0, 255)


def grid(w, h):
    def cuts(n):
        if n <= TILE:
            return [(0, n)]
        k = int(np.ceil((n - OVER) / (TILE - OVER)))
        step = (n - TILE) / (k - 1)
        return [(int(round(i * step)), int(round(i * step)) + TILE) for i in range(k)]
    return [(x0, y0, x1, y1) for (y0, y1) in cuts(h) for (x0, x1) in cuts(w)]


def plan(x8):
    lines = []
    for m in json.loads((x8 / "in/manifest.json").read_text()):
        for i, _ in enumerate(grid(m["w"], m["h"])):
            lines.append(f"{m['avb']} {m['offset']} {i}")
    (x8 / "jobs.txt").write_text("\n".join(lines) + "\n")
    print(len(lines), "tiles")


def gen(x8, avb, off, index):
    src = Image.open(x8 / "in" / avb / f"{off}.png").convert("RGB")
    box = grid(*src.size)[int(index)]
    folder = x8 / "tiles" / avb / off
    dst = folder / f"{index}.png"
    if dst.exists():
        return
    folder.mkdir(parents=True, exist_ok=True)
    crop = src.crop(box)
    if np.all(np.array(crop) == MAGENTA):  # nothing to draw
        Image.new("RGB", (crop.width * 2, crop.height * 2), MAGENTA).save(dst)
        return
    w, h = crop.size
    W, H = max(w, int(round(h / 1.5))), max(h, int(round(w / 1.5)))
    pad = Image.new("RGB", (W, H), MAGENTA)
    px, py = (W - w) // 2, (H - h) // 2
    pad.paste(crop, (px, py))
    ref, raw = folder / f"{index}.ref.png", folder / f"{index}.astra.png"
    pad.save(ref)
    head = next(m for m in json.loads((x8 / "in/manifest.json").read_text())
                if m["avb"] == avb and m["offset"] == int(off))["table"].startswith("faces")
    whole = box == (0, 0, src.width, src.height)
    what = ("a cartoon head" if head else "a cartoon figure") + (
        "" if whole else ", cropped: the picture continues past the edges, so do not close off, finish or frame "
        "anything at the edges")
    prompt = (f"This is {what} from a comic. Redraw it at the highest resolution available as a faithful "
              "high-resolution version of the input: every outline, shape, proportion, expression, colour and "
              "position must match the input exactly so the two can be overlaid. Do not add, remove or move "
              "anything: no extra hands, objects, hair strands or accessories. Only add fine detail: crisp eyes and "
              "lashes, clean individual hair strands, fabric texture and folds, smooth painted shading, razor-sharp "
              "dark ink outlines. Keep the plain solid magenta (#FF00FF) background wherever the input has it, no "
              "white outline, no shadow, no text.")
    for attempt in range(3):
        raw.unlink(missing_ok=True)
        task = (f"Use your image generation tool exactly once, with the input image {ref} as the reference, and this "
                f"prompt: '{prompt}' Save the result as {raw} and stop. Do not write any drawing code yourself; if "
                "you have no image generation tool, say so and stop.")
        with open(folder / f"{index}.log", "w") as f:
            try:
                subprocess.run([str(Path.home() / ".local/bin/codex"), "exec", "-m", "gpt-6.3-astra",
                                "--skip-git-repo-check", "--dangerously-bypass-approvals-and-sandbox",
                                "-C", str(folder), task], stdout=f, stderr=subprocess.STDOUT, timeout=1200)
            except subprocess.TimeoutExpired:
                pass
        if raw.exists():
            break
        time.sleep(30 * (attempt + 1))
    else:
        if "moderation_blocked" in (folder / f"{index}.log").read_text(errors="replace"):
            # The image service's safety check refused this crop. Leave it to the
            # painting: an all-magenta tile adds no detail, so this piece keeps the
            # smooth enlargement of the 4x painting.
            Image.new("RGB", (w * 2, h * 2), MAGENTA).save(dst)
            print("blocked", avb, off, index, flush=True)
            return
        print("FAILED", avb, off, index, flush=True)
        sys.exit(1)
    big = Image.open(raw).convert("RGB").resize((W * 2, H * 2), Image.LANCZOS)
    big.crop((px * 2, py * 2, (px + w) * 2, (py + h) * 2)).save(dst)
    print("ok", avb, off, index, flush=True)


def shift(ref, img, reach=24):
    """Translation (dy, dx) that best lines img up with ref, by phase correlation on grey."""
    a = ref.mean(2) - ref.mean(); b = img.mean(2) - img.mean()
    F = np.fft.fft2(a) * np.conj(np.fft.fft2(b))
    r = np.fft.ifft2(F / (np.abs(F) + 1e-6)).real
    h, w = r.shape
    best, at = -1e9, (0, 0)
    for dy in range(-reach, reach + 1):
        for dx in range(-reach, reach + 1):
            v = r[dy % h, dx % w]
            if v > best:
                best, at = v, (dy, dx)
    return at


def phase(a, b, reach):
    a = a - a.mean(); b = b - b.mean()
    if not a.any() or not b.any():
        return 0.0, 0.0, 0.0
    F = np.fft.fft2(a) * np.conj(np.fft.fft2(b))
    r = np.fft.ifft2(F / (np.abs(F) + 1e-6)).real
    h, w = r.shape
    best, at = -1e9, (0, 0)
    for dy in range(-reach, reach + 1):
        for dx in range(-reach, reach + 1):
            v = r[dy % h, dx % w]
            if v > best: best, at = v, (dy, dx)
    return float(at[0]), float(at[1]), float(best)

def local_align(ref, img, fig, block=96, reach=6):
    """Warp img onto ref with a smooth field of per-block shifts (blocks with little figure keep 0)."""
    H, W = ref.shape[:2]
    g1, g2 = ref.mean(2), img.mean(2)
    ny, nx = max(1, H // block), max(1, W // block)
    fy = np.zeros((ny, nx)); fx = np.zeros((ny, nx))
    for j in range(ny):
        for i in range(nx):
            y0, x0 = j * H // ny, i * W // nx; y1, x1 = (j + 1) * H // ny, (i + 1) * W // nx
            if fig[y0:y1, x0:x1].mean() < 0.3: continue
            dy, dx, peak = phase(g1[y0:y1, x0:x1], g2[y0:y1, x0:x1], reach)
            if peak > 0.05 and max(abs(dy), abs(dx)) < reach:
                fy[j, i], fx[j, i] = dy, dx
    # smooth: 3x3 median
    def med(a):
        p = np.pad(a, 1, mode="edge")
        return np.median(np.stack([p[y:y + a.shape[0], x:x + a.shape[1]] for y in range(3) for x in range(3)]), 0)
    fy, fx = med(fy), med(fx)
    # bilinear upsample of the field to full size (block centres)
    cy = (np.arange(H) + 0.5) * ny / H - 0.5; cx = (np.arange(W) + 0.5) * nx / W - 0.5
    def up(f):
        y0 = np.clip(np.floor(cy).astype(int), 0, ny - 1); y1 = np.clip(y0 + 1, 0, ny - 1); ty = np.clip(cy - y0, 0, 1)[:, None]
        x0 = np.clip(np.floor(cx).astype(int), 0, nx - 1); x1 = np.clip(x0 + 1, 0, nx - 1); tx = np.clip(cx - x0, 0, 1)[None, :]
        return (f[y0][:, x0] * (1 - ty) * (1 - tx) + f[y1][:, x0] * ty * (1 - tx) + f[y0][:, x1] * (1 - ty) * tx + f[y1][:, x1] * ty * tx)
    dyf, dxf = up(fy), up(fx)
    # out(y,x) = img(y - dy, x - dx)  (np.roll convention: positive shift moves content down/right)
    sy = np.clip(np.arange(H)[:, None] - dyf, 0, H - 1); sx = np.clip(np.arange(W)[None, :] - dxf, 0, W - 1)
    y0 = np.floor(sy).astype(int); x0 = np.floor(sx).astype(int); y1 = np.minimum(y0 + 1, H - 1); x1 = np.minimum(x0 + 1, W - 1)
    ty = (sy - y0)[..., None]; tx = (sx - x0)[..., None]
    out = img[y0, x0] * (1 - ty) * (1 - tx) + img[y1, x0] * ty * (1 - tx) + img[y0, x1] * (1 - ty) * tx + img[y1, x1] * ty * tx
    return out, fy, fx


def blur(a, sigma):
    r = int(3 * sigma)
    k = np.exp(-0.5 * (np.arange(-r, r + 1) / sigma) ** 2); k /= k.sum()
    for axis in (0, 1):
        pad = [(0, 0)] * 3; pad[axis] = (r, r)
        p = np.pad(a, pad, mode="edge")
        n = a.shape[axis]
        a = sum(k[i] * np.take(p, range(i, i + n), axis=axis) for i in range(2 * r + 1))
    return a


def compose(x8, avb, off):
    src = Image.open(x8 / "in" / avb / f"{off}.png").convert("RGB")
    w, h = src.size
    base = np.array(src.resize((w * 2, h * 2), Image.LANCZOS)).astype(np.float32)
    acc = np.zeros_like(base); wsum = np.zeros(base.shape[:2], np.float32)
    report = []
    for i, (x0, y0, x1, y1) in enumerate(grid(w, h)):
        t = np.array(Image.open(x8 / "tiles" / avb / off / f"{i}.png").convert("RGB")).astype(np.float32)
        ref = base[y0 * 2:y1 * 2, x0 * 2:x1 * 2]
        dy, dx = shift(ref, t)
        if max(abs(dy), abs(dx)) >= 24:  # no peak inside the reach: nothing to line up (mostly background)
            dy = dx = 0
        t = np.roll(t, (dy, dx), (0, 1))
        # Fine detail only where the tile drew the figure (magenta in the tile adds nothing).
        fig = ~((np.abs(t[:, :, 0] - 255) < 80) & (t[:, :, 1] < 100) & (np.abs(t[:, :, 2] - 255) < 80))
        # Then block by block: astra's lines may sit a few pixels off in places, which
        # would otherwise show as a faint second contour beside the painting's own.
        t, _, _ = local_align(ref, t, fig)
        fig = ~((np.abs(t[:, :, 0] - 255) < 80) & (t[:, :, 1] < 100) & (np.abs(t[:, :, 2] - 255) < 80))
        detail = (t - blur(t, SIGMA)) * fig[:, :, None]
        # How well the tile's added detail follows the painting's own edges (1 = exactly).
        # A tile that invents or moves something scores low and is listed for review.
        dt, db = detail.mean(2), (ref - blur(ref, SIGMA)).mean(2) * fig
        norm = float(np.sqrt((dt * dt).sum() * (db * db).sum()))
        score = float((dt * db).sum() / norm) if norm > 0 else None
        th, tw = ref.shape[:2]
        wy = np.ones(th, np.float32); wx = np.ones(tw, np.float32)
        f = OVER * 2
        if y0 > 0: wy[:f] = np.linspace(0, 1, f)
        if y1 < h: wy[-f:] = np.linspace(1, 0, f)
        if x0 > 0: wx[:f] = np.linspace(0, 1, f)
        if x1 < w: wx[-f:] = np.linspace(1, 0, f)
        wt = np.outer(wy, wx)
        acc[y0 * 2:y1 * 2, x0 * 2:x1 * 2] += detail * wt[:, :, None]
        wsum[y0 * 2:y1 * 2, x0 * 2:x1 * 2] += wt
        report.append({"tile": i, "shift": [dy, dx], "score": score})
    out = np.clip(base + acc / np.maximum(wsum, 1e-6)[:, :, None], 0, 255).astype(np.uint8)
    mask = np.array(Image.open(x8 / "in" / avb / f"{off}.mask.png").resize((w * 2, h * 2), Image.BILINEAR)) >= 128
    out[~mask] = MAGENTA
    folder = x8 / "out" / avb
    folder.mkdir(parents=True, exist_ok=True)
    Image.fromarray(out).save(folder / f"{off}.png")
    (folder / f"{off}.json").write_text(json.dumps(report))
    print("composed", avb, off, min((r["score"] for r in report if r["score"] is not None), default=None), flush=True)


def compose_ready(x8):
    """Compose every painting whose tiles are all drawn and that is not composed yet."""
    for m in json.loads((x8 / "in/manifest.json").read_text()):
        avb, off = m["avb"], str(m["offset"])
        tiles = x8 / "tiles" / avb / off
        if (x8 / "out" / avb / f"{off}.json").exists():
            continue
        if all((tiles / f"{i}.png").exists() for i in range(len(grid(m["w"], m["h"])))):
            compose(x8, avb, off)


S = 8


def bmp_size(blob):
    return struct.unpack_from("<ii", blob, 18)


def enlarge_mono(blob):
    """Covered (True) at 8x, from a 4x mono BMP, by bilinear enlargement and a 50% cut."""
    im = Image.open(io.BytesIO(blob)).convert("L")
    return np.array(im.resize((im.width * 2, im.height * 2), Image.BILINEAR)) < 128


def grow_step(cover, i):
    p = np.pad(cover, 1)
    out = p[1:-1, 1:-1] | p[:-2, 1:-1] | p[2:, 1:-1] | p[1:-1, :-2] | p[1:-1, 2:]
    if i % 2 == 0:  # square and cross steps in turn: an octagon, close to a disc
        out |= p[:-2, :-2] | p[:-2, 2:] | p[2:, :-2] | p[2:, 2:]
    return out


def nimbus(mask, aura, limit=160):
    """The white outline, redrawn at an even width around the figure.

    The 4x outline planes step in places (Hugh's cheeks), which shows as
    stairs on large screens. The figure is grown by the drawn outline's
    typical width (twice the distance at which half of it is covered) and
    rounded, so the new outline is about as wide as the old one but smooth.
    """
    ring = aura & ~mask
    total = int(ring.sum())
    if total == 0:
        return aura
    grown, i = mask.copy(), 0
    while i < limit and (grown & ring).sum() < total / 2:
        grown = grow_step(grown, i); i += 1
    half = grown.copy()
    for j in range(i, 2 * i):
        grown = grow_step(grown, j)
    # Rounded by a third of its width, so spiky edges (fur, hair) give a smooth
    # sticker-like border instead of steps; never thinner than half its width.
    soft = Image.fromarray(np.where(grown, 255, 0).astype(np.uint8)).filter(ImageFilter.GaussianBlur(max(2.0, 0.7 * i)))
    return (np.array(soft) >= 128) | half | mask


def mono_plane(base, covered):
    h, w = covered.shape
    stride = (w + 31) // 32 * 4
    bits = np.packbits(~covered, axis=1)  # 1 = white (uncovered)
    rows = np.zeros((h, stride), np.uint8); rows[:, :bits.shape[1]] = bits
    raw = rows[::-1].tobytes()
    packed = zlib.compress(raw, 9)
    return base + b"CCHAT-Z1" + struct.pack("<III", S, len(raw), len(packed)) + packed


def jpeg_plane(base, rgb):
    h, w = rgb.shape[:2]
    out = io.BytesIO()
    Image.fromarray(rgb).save(out, "JPEG", quality=92, subsampling=0, optimize=True)
    jpeg = out.getvalue()
    return base + b"CCHAT-J3" + struct.pack("<III", S, (w * 3 + 3 & ~3) * h, len(jpeg)) + jpeg



def compact(data, starts, report):
    """The file with only the resources it still refers to, offsets repointed.

    Writing appends the 8x planes; the 4x planes they replace stay behind,
    unreferenced. `starts` holds every resource start the file has had, so
    each kept resource runs to the next start (or the end of the file).
    """
    if any(r["offset_adjustment"] or r["table"] == "backdrop" for r in report["pose_records"]):
        return data  # layouts the writer does not use; leave them as they are
    bounds = sorted(set(starts) | {len(data)})
    base = report["resource_start"]
    out = bytearray(data[:base])
    moved = {}
    for off in sorted(set(report["resource_offsets"])):
        end = next(b for b in bounds if b > off)
        moved[off] = len(out)
        out += data[off:end]
    for r in report["pose_records"]:
        struct.pack_into("<iii", out, r["record_offset"], *(moved[o] if o else 0 for o in r["image_offsets"]))
    icon = report["metadata"].get("icon")
    if icon:
        old = struct.pack("<i", icon["offset"])
        at = bytes(out[:base]).find(old)
        if at < 0 or bytes(out[:base]).find(old, at + 1) >= 0:
            raise SystemExit("icon offset not found once in the header")
        struct.pack_into("<i", out, at, moved[icon["offset"]])
    return out


def write(x8, name):
    """Write the composed 8x paintings into every edition of the character (pack)."""
    for pack in ("comicart", "artpack1"):
        path = ROOT / "clients/windows" / pack / f"{name}.avb"
        manifest = [m for m in json.loads((x8 / "in/manifest.json").read_text())
                    if m["avb"] == name and m.get("pack", pack) == pack]
        if path.is_file() and manifest:
            write_pack(x8, path, manifest)


def write_pack(x8, path, manifest):
    name = path.stem
    data = bytearray(path.read_bytes())
    report = CODEC["inventory"].parse_file(path)
    palette = report["metadata"].get("global_palette_rgb")
    starts = set(report["resource_offsets"])
    written = {}
    for m in manifest:
        painting = x8 / "out" / name / f"{m['offset']}.png"
        if not painting.exists():
            continue
        record = next(r for r in report["pose_records"] if r["image_offsets"][0] == m["offset"])
        if any(record["image_formats"][i] for i in range(3) if record["image_offsets"][i]):
            raise SystemExit(f"{name} {m['offset']}: not plain BMP planes")
        p = BUILD["read_planes"](bytes(data), record, palette)
        w1, h1 = bmp_size(p["drawing"])
        rgb = np.array(Image.open(painting).convert("RGB"))
        if rgb.shape[:2] != (h1 * S, w1 * S):
            raise SystemExit(f"{painting}: {rgb.shape[1]}x{rgb.shape[0]} is not 8x of {w1}x{h1}")
        mask = enlarge_mono(p["maskHD"])
        rgb[~mask] = 255
        blobs = [jpeg_plane(p["drawing"], rgb), mono_plane(p["mask"], mask), mono_plane(p["aura"], nimbus(mask, enlarge_mono(p["auraHD"])))]
        at = []
        for blob in blobs:
            at.append(len(data)); starts.add(len(data)); data += blob
        written[m["offset"]] = at
    changed = 0
    for r in report["pose_records"]:  # ditto records (offset 0) follow the pose before them
        if r["image_offsets"][0] in written:
            off = r["image_offsets"][0]
            struct.pack_into("<iii", data, r["record_offset"], *(o - r["offset_adjustment"] for o in written[off]))
            changed += 1
    path.write_bytes(data)
    grown = CODEC["inventory"].parse_file(path)
    out = compact(bytes(data), starts, grown)
    path.write_bytes(out)
    check = CODEC["inventory"].parse_file(path)
    if not check["valid"]:
        raise SystemExit(f"{path.name}: {check['issues']}")
    # Compacting must not change a single plane or the icon.
    for a, b in zip(grown["pose_records"], check["pose_records"]):
        if a["image_offsets"][0] and BUILD["read_planes"](bytes(data), a, palette) != BUILD["read_planes"](bytes(out), b, palette):
            raise SystemExit(f"{path.name}: {a['table']} {a['index']} changed while compacting")
    if grown["metadata"].get("icon"):
        i, j = grown["metadata"]["icon"]["offset"], check["metadata"]["icon"]["offset"]
        size = min(b for b in starts | {len(data)} if b > i) - i
        if data[i:i + size] != out[j:j + size]:
            raise SystemExit(f"{path.name}: icon changed while compacting")
    print(f"{path.parent.name}/{name}: {len(written)} paintings at 8x, {changed} poses repointed, "
          f"{len(out) // 1048576} MB ({(len(data) - len(out)) // 1048576} MB of replaced planes dropped)")


if __name__ == "__main__":
    if len(sys.argv) < 3:
        raise SystemExit(__doc__)
    cmd, work, rest = sys.argv[1], Path(sys.argv[2]), sys.argv[3:]
    {"extract": lambda: extract(work), "plan": lambda: plan(work), "gen": lambda: gen(work, *rest[:3]),
     "compose": lambda: compose(work, *rest[:2]),
     "compose-ready": lambda: compose_ready(work), "write": lambda: write(work, rest[0])}[cmd]()
