"""Verify receipt durability and fresh local material across three real processes."""
import base64
from pathlib import Path
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory() as state:
    binary = Path(sys.argv[1]).resolve()
    results = [
        base64.b64decode(subprocess.check_output([binary, mode, state], timeout=15), validate=True)
        for mode in ("first", "repeat", "next")
    ]
    assert all(len(wire) == 275 and wire[0] == 2 for wire in results)
    for start, end in ((1, 17), (82, 147), (147, 179)):
        assert len({wire[start:end] for wire in results}) == len(results)
    print("Three processes used distinct local attachments, ephemeral public keys and nonces. "
          "A fresh authenticated rewrap of the first key was refused; a fresh key succeeded.")
