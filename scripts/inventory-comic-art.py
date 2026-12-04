#!/usr/bin/env python3
"""Read-only structural inventory for Comic Chat AVB avatars and BGB backdrops.

The tool reports metadata and pose resource offsets. It never writes to source
art, and deliberately does not decode or re-encode image payloads.
"""
from __future__ import annotations

import argparse
import json
import struct
from pathlib import Path


class FormatError(ValueError):
    pass


HEADER = struct.Struct("<HHH")
AVB_MAGIC = {0x0081, 0x8181}
TYPES = {1: "simple-avatar", 2: "complex-avatar", 3: "backdrop"}
OLD_TAGS = {
    1: "name", 2: "flags", 3: "icon", 4: "faces", 5: "torsos",
    6: "start-data", 7: "end-data", 8: "style", 9: "bodies",
    10: "faces2", 11: "torsos2", 12: "bodies2",
}
NEW_TAGS = {
    256: "icon-new", 257: "color-palette", 258: "backdrop",
    259: "copyright", 260: "original-url", 261: "override-url",
    262: "usage-flags", 263: "offset-adjustment",
}
# (record byte size, resource offset field positions, old/new record code)
RECORDS = {
    4: (43, (0, 4, 8), 10, (33, (0, 4, 8))),
    5: (35, (0, 4, 8), 11, (25, (0, 4, 8))),
    9: (35, (0, 4, 8), 12, (25, (0, 4, 8))),
}


def need(data: bytes, offset: int, count: int, what: str) -> bytes:
    if offset < 0 or count < 0 or offset + count > len(data):
        raise FormatError(f"truncated {what} at 0x{offset:x}")
    return data[offset:offset + count]


def parse_file(path: Path) -> dict:
    data = path.read_bytes()
    if len(data) < HEADER.size:
        raise FormatError("file is shorter than the 6-byte AVB header")
    magic, kind, version = HEADER.unpack_from(data)
    if magic not in AVB_MAGIC:
        raise FormatError(f"bad AVB magic 0x{magic:04x}")
    if kind not in TYPES:
        raise FormatError(f"unknown AVB type {kind}")
    result = {"file": str(path), "bytes": len(data), "format": path.suffix.lower()[1:],
              "kind": TYPES[kind], "version": version, "metadata": {},
              "pose_records": [], "resource_offsets": [], "valid": True, "issues": []}
    pos, base, adj, ended = HEADER.size, 0, 0, False
    while pos < len(data):
        tag_at = pos
        tag = struct.unpack("<h", need(data, pos, 2, "tag"))[0]
        pos += 2
        size = None
        if tag >= 256:
            size = struct.unpack("<h", need(data, pos, 2, "tag size"))[0]
            pos += 2
            if size < 0:
                raise FormatError(f"negative size for tag {tag}")
            payload_end = pos + size
            need(data, pos, size, f"tag {tag} payload")
        else:
            payload_end = None
        name = OLD_TAGS.get(tag, NEW_TAGS.get(tag, f"tag-{tag}"))
        if tag == 6:
            base = pos
            ended = True
            result["resource_start"] = base
            break
        if tag in (1, 260, 261, 259):
            end = data.find(b"\0", pos, payload_end if payload_end is not None else len(data))
            if end < 0:
                raise FormatError(f"unterminated {name} string at 0x{pos:x}")
            result["metadata"][name] = data[pos:end].decode("utf-8", "replace")
            pos = end + 1
        elif tag in (2, 8, 262):
            width = 1 if tag == 262 else 2
            raw = need(data, pos, width, name)
            result["metadata"][name] = int.from_bytes(raw, "little", signed=(width == 2))
            pos += width
        elif tag in (4, 5, 9, 10, 11, 12):
            # Table tags have no payload length; each has a count plus fixed records.
            count = struct.unpack("<h", need(data, pos, 2, f"{name} count"))[0]
            pos += 2
            base_tag = {10: 4, 11: 5, 12: 9}.get(tag, tag)
            old_size, offsets, new_tag, new_info = RECORDS[base_tag]
            rec_size, fields = (old_size, offsets) if tag == base_tag else new_info
            if count < 0 or count > 4096:
                raise FormatError(f"implausible {name} count {count}")
            table = need(data, pos, count * rec_size, f"{name} records")
            refs = []
            for i in range(count):
                rec = table[i * rec_size:(i + 1) * rec_size]
                offs = [struct.unpack_from("<i", rec, field)[0] for field in fields]
                offsets_used = [v + adj for v in offs if v]
                refs.extend(offsets_used)
                record = {"table": name, "index": i,
                          "record_offset": pos + i * rec_size, "offset_adjustment": adj,
                          "emotion": struct.unpack_from("<H", rec, 12)[0], "intensity": rec[14],
                          "anchors": list(struct.unpack_from("<6h" if base_tag == 4 else "<2h", rec, 15)),
                          "resource_offsets": offsets_used,
                          "image_offsets": [v + adj if v else 0 for v in offs]}
                # New records append per-image format and palette-type bytes.
                # Legacy records predate those fields and imply plain BMPs.
                if tag in (10, 11, 12):
                    record["image_formats"] = list(rec[-6:-3])
                    record["palette_types"] = list(rec[-3:])
                else:
                    record["image_formats"] = [0, 0, 0]
                    record["palette_types"] = [0, 0, 0]
                result["pose_records"].append(record)
            result["metadata"][name + "_count"] = count
            result["resource_offsets"].extend(refs)
            pos += count * rec_size
        elif tag in (3, 256):
            if tag == 256 and size < 6:
                raise FormatError("truncated icon record")
            off = struct.unpack("<i", need(data, pos, 4, "icon offset"))[0] + adj
            pos += 4
            fmt, pal = (0, 0) if tag == 3 else struct.unpack_from("<BB", data, pos)
            if off:
                result["resource_offsets"].append(off)
                result["metadata"]["icon"] = {"offset": off, "format": fmt, "palette": pal}
        elif tag == 257:
            raw = need(data, pos, size or 0, "global palette")
            if len(raw) >= 2:
                count = struct.unpack_from("<h", raw)[0]
                if count < 0 or 2 + count * 3 > len(raw):
                    raise FormatError("invalid global palette")
                result["metadata"]["global_palette_rgb"] = [
                    list(raw[2 + i * 3:5 + i * 3]) for i in range(count)
                ]
        elif tag == 258:
            if size != 6:
                raise FormatError("invalid backdrop record size")
            off, fmt, pal = struct.unpack_from("<IBB", data, pos)
            off += adj
            result["resource_offsets"].append(off)
            result["pose_records"].append({"table": "backdrop", "index": 0,
                "record_offset": pos, "offset_adjustment": adj,
                "image_offsets": [off, 0, 0], "image_formats": [fmt, 0, 0],
                "palette_types": [pal, 0, 0], "resource_offsets": [off]})
        elif tag == 263:
            adj += struct.unpack("<i", need(data, pos, 4, "offset adjustment"))[0]
        # Known sized fields and unknown future fields can safely be skipped by size.
        if payload_end is not None:
            if pos > payload_end:
                raise FormatError(f"tag {name} consumed beyond its declared size")
            pos = payload_end
        elif pos == tag_at + 2:
            raise FormatError(f"cannot determine length of legacy tag {tag}")
    if not ended:
        raise FormatError("missing start-data marker")
    for off in result["resource_offsets"]:
        if off < base or off >= len(data):
            result["issues"].append(f"resource offset 0x{off:x} outside resource area/file")
    result["valid"] = not result["issues"]
    return result


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("paths", nargs="+", type=Path, help="AVB/BGB files or directories")
    parser.add_argument("-o", "--output", type=Path, help="write JSON report (default: stdout)")
    args = parser.parse_args()
    files = []
    for p in args.paths:
        if p.is_dir():
            files.extend(sorted(x for x in p.rglob("*") if x.is_file() and x.suffix.lower() in (".avb", ".bgb")))
        else:
            files.append(p)
    if args.output and any(args.output.resolve() == p.resolve() for p in files):
        parser.error("the JSON output path must not overwrite an input art file")
    reports = []
    for path in files:
        try:
            reports.append(parse_file(path))
        except (OSError, FormatError, struct.error) as exc:
            reports.append({"file": str(path), "valid": False, "issues": [str(exc)]})
    rendered = json.dumps(reports, indent=2, ensure_ascii=False) + "\n"
    if args.output:
        args.output.write_text(rendered, encoding="utf-8")
    else:
        print(rendered, end="")
    return 1 if any(not r["valid"] for r in reports) else 0


if __name__ == "__main__":
    raise SystemExit(main())
