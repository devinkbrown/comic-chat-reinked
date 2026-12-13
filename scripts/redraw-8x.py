#!/usr/bin/env python3
"""Redraw the character paintings at 8x with Codex's astra model.

    python3 scripts/redraw-8x.py extract WORK          every 4x painting -> WORK/in (+ manifest.json)
    python3 scripts/redraw-8x.py plan WORK             tiles to draw -> WORK/jobs.txt
    python3 scripts/redraw-8x.py gen WORK AVB OFF I    draw one tile with astra (codex exec)
    python3 scripts/redraw-8x.py compose WORK AVB OFF  tiles -> WORK/out/AVB/OFF.png at 8x
    python3 scripts/redraw-8x.py write WORK AVB        8x paintings -> clients/windows/<pack>/AVB.avb

Run the tiles in parallel, e.g.
    xargs -P 12 -L 1 sh -c 'python3 scripts/redraw-8x.py gen WORK $0 $1 $2' < WORK/jobs.txt

Astra returns about 1.5 megapixels per image, so each 4x painting is cut into
tiles of at most TILE x TILE 4x pixels, overlapping by OVER, and each tile comes
back at 2x (8x). Compose lines each tile up with the 4x painting (phase
correlation) and keeps only the tile's fine detail (above a Gaussian of SIGMA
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
from PIL import Image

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
        t = np.roll(t, (dy, dx), (0, 1))
        detail = t - blur(t, SIGMA)
        # Fine detail only where the tile drew the figure (magenta in the tile adds nothing).
        fig = ~((np.abs(t[:, :, 0] - 255) < 80) & (t[:, :, 1] < 100) & (np.abs(t[:, :, 2] - 255) < 80))
        detail *= fig[:, :, None]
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
        report.append((i, dy, dx))
    out = np.clip(base + acc / np.maximum(wsum, 1e-6)[:, :, None], 0, 255).astype(np.uint8)
    mask = np.array(Image.open(x8 / "in" / avb / f"{off}.mask.png").resize((w * 2, h * 2), Image.BILINEAR)) >= 128
    out[~mask] = MAGENTA
    folder = x8 / "out" / avb
    folder.mkdir(parents=True, exist_ok=True)
    Image.fromarray(out).save(folder / f"{off}.png")
    print("composed", avb, off, "shifts", report)


S = 8


def bmp_size(blob):
    return struct.unpack_from("<ii", blob, 18)


def enlarge_mono(blob):
    """Covered (True) at 8x, from a 4x mono BMP, by bilinear enlargement and a 50% cut."""
    im = Image.open(io.BytesIO(blob)).convert("L")
    return np.array(im.resize((im.width * 2, im.height * 2), Image.BILINEAR)) < 128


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



def write(x8, name):
    repo = ROOT
    path = next(p for p in (repo / "clients/windows/comicart" / f"{name}.avb", repo / "clients/windows/artpack1" / f"{name}.avb")
                if p.is_file())
    manifest = [m for m in json.loads((x8 / "in/manifest.json").read_text()) if m["avb"] == name]
    data = bytearray(path.read_bytes())
    report = CODEC["inventory"].parse_file(path)
    palette = report["metadata"].get("global_palette_rgb")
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
        blobs = [jpeg_plane(p["drawing"], rgb), mono_plane(p["mask"], mask), mono_plane(p["aura"], enlarge_mono(p["auraHD"]))]
        at = []
        for blob in blobs:
            at.append(len(data)); data += blob
        written[m["offset"]] = at
    changed = 0
    for r in report["pose_records"]:  # ditto records (offset 0) follow the pose before them
        if r["image_offsets"][0] in written:
            off = r["image_offsets"][0]
            struct.pack_into("<iii", data, r["record_offset"], *(o - r["offset_adjustment"] for o in written[off]))
            changed += 1
    path.write_bytes(data)
    check = CODEC["inventory"].parse_file(path)
    if not check["valid"]:
        raise SystemExit(f"{path.name}: {check['issues']}")
    print(f"{name}: {len(written)} paintings at 8x, {changed} poses repointed, {len(data) // 1048576} MB")


if __name__ == "__main__":
    if len(sys.argv) < 3:
        raise SystemExit(__doc__)
    cmd, work, rest = sys.argv[1], Path(sys.argv[2]), sys.argv[3:]
    {"extract": lambda: extract(work), "plan": lambda: plan(work), "gen": lambda: gen(work, *rest[:3]),
     "compose": lambda: compose(work, *rest[:2]), "write": lambda: write(work, rest[0])}[cmd]()
