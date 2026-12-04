"""Generate Qt's pose rule table from the original English Win32 resources."""
from pathlib import Path
import json
import re
import sys

source, target = map(Path, sys.argv[1:])
rows = re.findall(r'^\s*ID_RULE_(\w+)\s+"((?:[^"\r\n]|"")*)"\s*$', source.read_text(encoding="cp1252"), re.M)
emotions = "SHOUT LAUGH HAPPY SAD POINTOTHER POINTSELF WAVE COY ANGRY SCARED BORED".split()
rules = {name: text.replace('""', '"').replace(r"\n", "\n") for name, text in rows}
with target.open("w", encoding="utf-8", newline="\n") as out:
    out.write("// Generated from the classic client's STRINGTABLE.\n")
    for name in emotions:
        out.write(f"rules.load(comic_pose::Emotion::{name.lower()}, {json.dumps(rules[name])});\n")
